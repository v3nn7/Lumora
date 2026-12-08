#include "editor/McpServer.hpp"

#include "assets/Material.hpp"
#include "common/QtLogSink.hpp"
#include "core/FileSystem.hpp"
#include "core/Log.hpp"
#include "core/Uuid.hpp"
#include "core/Version.hpp"
#include "editor/EditorContext.hpp"
#include "editor/PlutoAnalyzer.hpp"
#include "scene/ComponentRegistry.hpp"
#include "scene/Components.hpp"
#include "scene/Scene.hpp"
#include "scene/SceneSerializer.hpp"

#include <nlohmann/json.hpp>

#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace lumora::editor {

using json = nlohmann::json;

namespace {

constexpr qsizetype kMaxHttpBodyBytes = 8 * 1024 * 1024;
constexpr const char* kProtocolVersion = "2025-03-26";

json vec3ToJson(const glm::vec3& v) { return json::array({v.x, v.y, v.z}); }

std::optional<glm::vec3> jsonToVec3(const json& j) {
    if (j.is_array() && j.size() == 3 && j[0].is_number() && j[1].is_number() && j[2].is_number()) {
        return glm::vec3(j[0].get<float>(), j[1].get<float>(), j[2].get<float>());
    }
    if (j.is_object() && j.contains("x") && j.contains("y") && j.contains("z") && j["x"].is_number() &&
        j["y"].is_number() && j["z"].is_number()) {
        return glm::vec3(j["x"].get<float>(), j["y"].get<float>(), j["z"].get<float>());
    }
    return std::nullopt;
}

const char* fieldKindName(FieldKind k) {
    switch (k) {
        case FieldKind::Bool: return "bool";
        case FieldKind::Int: return "int";
        case FieldKind::Float: return "float";
        case FieldKind::Vec3: return "vec3";
        case FieldKind::Color: return "color";
        case FieldKind::Enum: return "enum";
        case FieldKind::String: return "string";
        case FieldKind::Asset: return "asset";
    }
    return "unknown";
}

json fieldValueToJson(const FieldDesc& field, const FieldValue& v) {
    switch (field.kind) {
        case FieldKind::Bool: return std::get<bool>(v);
        case FieldKind::Int: return std::get<int>(v);
        case FieldKind::Enum: {
            const int idx = std::get<int>(v);
            if (idx >= 0 && static_cast<std::size_t>(idx) < field.enumLabels.size()) {
                return field.enumLabels[static_cast<std::size_t>(idx)];
            }
            return idx;
        }
        case FieldKind::Float: return std::get<float>(v);
        case FieldKind::Vec3:
        case FieldKind::Color: return vec3ToJson(std::get<glm::vec3>(v));
        case FieldKind::String:
        case FieldKind::Asset: return std::get<std::string>(v);
    }
    return nullptr;
}

std::optional<FieldValue> jsonToFieldValue(const FieldDesc& field, const json& v, std::string& error) {
    switch (field.kind) {
        case FieldKind::Bool:
            if (v.is_boolean()) return FieldValue(v.get<bool>());
            error = "expected boolean";
            return std::nullopt;
        case FieldKind::Int:
            if (v.is_number_integer()) return FieldValue(v.get<int>());
            if (v.is_number()) return FieldValue(static_cast<int>(std::lround(v.get<double>())));
            error = "expected integer";
            return std::nullopt;
        case FieldKind::Float:
            if (v.is_number()) return FieldValue(v.get<float>());
            error = "expected number";
            return std::nullopt;
        case FieldKind::Vec3:
        case FieldKind::Color:
            if (auto vec = jsonToVec3(v)) return FieldValue(*vec);
            error = "expected [x, y, z] or {x, y, z}";
            return std::nullopt;
        case FieldKind::Enum:
            if (v.is_number_integer()) {
                const int idx = v.get<int>();
                if (idx >= 0 && static_cast<std::size_t>(idx) < field.enumLabels.size()) return FieldValue(idx);
                error = "enum index out of range";
                return std::nullopt;
            }
            if (v.is_string()) {
                const std::string s = v.get<std::string>();
                for (std::size_t i = 0; i < field.enumLabels.size(); ++i) {
                    if (field.enumLabels[i] == s) return FieldValue(static_cast<int>(i));
                }
                error = "unknown enum label '" + s + "'";
                return std::nullopt;
            }
            error = "expected enum index or label string";
            return std::nullopt;
        case FieldKind::String:
        case FieldKind::Asset:
            if (v.is_string()) return FieldValue(v.get<std::string>());
            error = "expected string";
            return std::nullopt;
    }
    error = "unsupported field kind";
    return std::nullopt;
}

entt::entity resolveEntity(const Scene& scene, const json& args, const char* uuidKey = "uuid",
                           const char* nameKey = "name") {
    if (args.contains(uuidKey) && args[uuidKey].is_string()) {
        if (auto id = Uuid::parse(args[uuidKey].get<std::string>())) {
            const entt::entity e = scene.findByUuid(*id);
            if (e != entt::null) return e;
        }
    }
    if (args.contains(nameKey) && args[nameKey].is_string()) {
        const std::string target = args[nameKey].get<std::string>();
        entt::entity found = entt::null;
        scene.forEachDepthFirst([&](entt::entity e, int) {
            if (found == entt::null && scene.nameOf(e) == target) found = e;
        });
        if (found != entt::null) return found;
    }
    return entt::null;
}

std::optional<std::filesystem::path> resolveSafeProjectPath(const std::filesystem::path& root,
                                                            const std::string& relPath, std::string& error) {
    if (root.empty()) {
        error = "no project directory available";
        return std::nullopt;
    }
    if (relPath.empty()) {
        error = "path is empty";
        return std::nullopt;
    }
    std::filesystem::path rel(relPath);
    if (rel.is_absolute()) {
        error = "path must be relative to the project root";
        return std::nullopt;
    }
    std::error_code ec;
    const auto canonRoot = std::filesystem::weakly_canonical(root, ec);
    if (ec) {
        error = "invalid project root";
        return std::nullopt;
    }
    const auto candidate = std::filesystem::weakly_canonical(canonRoot / rel, ec);
    if (ec) {
        error = "invalid path";
        return std::nullopt;
    }
    const auto relCheck = std::filesystem::relative(candidate, canonRoot, ec);
    if (ec || relCheck.empty() || relCheck.native().starts_with(std::filesystem::path("..").native())) {
        error = "path escapes the project directory";
        return std::nullopt;
    }
    return candidate;
}

json makeToolResult(const json& payload, bool isError = false) {
    return json{
        {"content", json::array({json{{"type", "text"}, {"text", payload.is_string() ? payload.get<std::string>() : payload.dump(2)}}})},
        {"isError", isError},
    };
}

json makeToolError(const std::string& message) {
    return makeToolResult(json{{"error", message}}, true);
}

json makeJsonRpcError(const json& id, int code, const std::string& message) {
    return json{
        {"jsonrpc", "2.0"},
        {"id", id},
        {"error", {{"code", code}, {"message", message}}},
    };
}

const char* logLevelName(LogLevel level) {
    switch (level) {
        case LogLevel::Trace: return "trace";
        case LogLevel::Debug: return "debug";
        case LogLevel::Info: return "info";
        case LogLevel::Warn: return "warn";
        case LogLevel::Error: return "error";
        case LogLevel::Fatal: return "fatal";
    }
    return "info";
}

LogLevel parseLogLevel(const std::string& s) {
    if (s == "trace") return LogLevel::Trace;
    if (s == "debug") return LogLevel::Debug;
    if (s == "warn" || s == "warning") return LogLevel::Warn;
    if (s == "error") return LogLevel::Error;
    if (s == "fatal") return LogLevel::Fatal;
    return LogLevel::Info;
}

json serializeEntitySummary(const Scene& scene, entt::entity e) {
    const auto& tr = scene.registry().get<TransformComponent>(e);
    json comps = json::array();
    for (const ComponentDesc& d : ComponentRegistry::builtin().components()) {
        if (d.has(scene.registry(), e)) comps.push_back(d.id);
    }
    const entt::entity parent = scene.parentOf(e);
    return json{
        {"uuid", scene.uuidOf(e).toString()},
        {"name", scene.nameOf(e)},
        {"parent", parent != entt::null ? json(scene.uuidOf(parent).toString()) : json(nullptr)},
        {"position", vec3ToJson(tr.position)},
        {"rotationDeg", vec3ToJson(tr.rotationDeg)},
        {"scale", vec3ToJson(tr.scale)},
        {"components", std::move(comps)},
    };
}

json serializeEntityFull(const Scene& scene, entt::entity e) {
    json out = serializeEntitySummary(scene, e);
    json compData = json::object();
    for (const ComponentDesc& d : ComponentRegistry::builtin().components()) {
        if (!d.has(scene.registry(), e)) continue;
        json fields = json::object();
        for (const FieldDesc& f : d.fields) {
            fields[f.id] = fieldValueToJson(f, f.get(scene.registry(), e));
        }
        compData[d.id] = std::move(fields);
    }
    out["componentData"] = std::move(compData);
    return out;
}

} // namespace

McpServer::McpServer(EditorContext& ctx, Callbacks callbacks, QObject* parent)
    : QObject(parent), ctx_(ctx), cb_(std::move(callbacks)), server_(new QTcpServer(this)) {
    sessionId_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    connect(server_, &QTcpServer::newConnection, this, &McpServer::onNewConnection);
}

McpServer::~McpServer() { stop(); }

bool McpServer::start(std::uint16_t port, bool fallbackRange) {
    stop();
    lastError_.clear();
    const int attempts = (port != 0 && fallbackRange) ? 10 : 1;
    for (int i = 0; i < attempts; ++i) {
        const auto candidate = static_cast<quint16>(port == 0 ? 0 : port + i);
        if (server_->listen(QHostAddress::LocalHost, candidate)) {
            log::info("MCP", "listening on http://127.0.0.1:{}/mcp", server_->serverPort());
            emit stateChanged(true, server_->serverPort());
            return true;
        }
        lastError_ = server_->errorString();
    }
    log::warn("MCP", "failed to listen on 127.0.0.1:{}: {}", port, lastError_.toStdString());
    emit stateChanged(false, 0);
    return false;
}

void McpServer::stop() {
    for (auto it = buffers_.begin(); it != buffers_.end(); ++it) {
        if (QTcpSocket* s = it.key()) {
            s->disconnect(this);
            s->close();
            s->deleteLater();
        }
    }
    buffers_.clear();
    const bool wasListening = server_->isListening();
    if (wasListening) {
        server_->close();
        log::info("MCP", "server stopped");
        emit stateChanged(false, 0);
    }
}

bool McpServer::isRunning() const noexcept { return server_->isListening(); }

std::uint16_t McpServer::port() const noexcept { return server_->isListening() ? server_->serverPort() : 0; }

QString McpServer::endpointUrl() const {
    return isRunning() ? QStringLiteral("http://127.0.0.1:%1/mcp").arg(port()) : QString();
}

QString McpServer::clientConfigJson() const {
    const std::uint16_t p = isRunning() ? port() : kDefaultPort;
    const json cfg = {
        {"mcpServers",
         {{"lumora",
           {{"url", std::string("http://127.0.0.1:") + std::to_string(p) + "/mcp"}}}}},
    };
    return QString::fromStdString(cfg.dump(2));
}

void McpServer::onNewConnection() {
    while (QTcpSocket* socket = server_->nextPendingConnection()) {
        buffers_.insert(socket, ConnectionBuffer{});
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { onReadyRead(socket); });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
            buffers_.remove(socket);
            socket->deleteLater();
        });
    }
}

void McpServer::onReadyRead(QTcpSocket* socket) {
    auto it = buffers_.find(socket);
    if (it == buffers_.end()) return;
    it->data.append(socket->readAll());
    if (it->data.size() > kMaxHttpBodyBytes + 65536) {
        sendHttpResponse(socket, 413, "Payload Too Large", "application/json",
                         R"({"error":"request too large"})");
        socket->disconnectFromHost();
        return;
    }

    while (true) {
        const qsizetype headerEnd = it->data.indexOf("\r\n\r\n");
        if (headerEnd < 0) return;
        const QByteArray rawHeader = it->data.left(headerEnd);
        qsizetype contentLength = 0;
        for (const QByteArray& line : rawHeader.split('\n')) {
            const QByteArray trimmed = line.trimmed();
            const qsizetype colon = trimmed.indexOf(':');
            if (colon <= 0) continue;
            if (trimmed.left(colon).trimmed().toLower() == "content-length") {
                bool ok = false;
                const qsizetype len = trimmed.mid(colon + 1).trimmed().toLongLong(&ok);
                if (ok && len >= 0) contentLength = len;
            }
        }
        if (contentLength > kMaxHttpBodyBytes) {
            sendHttpResponse(socket, 413, "Payload Too Large", "application/json",
                             R"({"error":"body too large"})");
            socket->disconnectFromHost();
            return;
        }
        const qsizetype totalNeeded = headerEnd + 4 + contentLength;
        if (it->data.size() < totalNeeded) return;
        const QByteArray body = it->data.mid(headerEnd + 4, contentLength);
        it->data.remove(0, totalNeeded);
        processHttpRequest(socket, rawHeader, body);
        if (!buffers_.contains(socket) || socket->state() != QAbstractSocket::ConnectedState) return;
        it = buffers_.find(socket);
    }
}

void McpServer::processHttpRequest(QTcpSocket* socket, const QByteArray& rawHeader, const QByteArray& body) {
    const QList<QByteArray> lines = rawHeader.split('\n');
    if (lines.isEmpty()) {
        sendHttpResponse(socket, 400, "Bad Request", "application/json", R"({"error":"empty request"})");
        return;
    }
    const QList<QByteArray> requestLine = lines.front().trimmed().split(' ');
    if (requestLine.size() < 2) {
        sendHttpResponse(socket, 400, "Bad Request", "application/json", R"({"error":"malformed request line"})");
        return;
    }
    const QByteArray method = requestLine[0].toUpper();
    QByteArray path = requestLine[1];
    if (const qsizetype q = path.indexOf('?'); q >= 0) path = path.left(q);

    if (method == "OPTIONS") {
        sendHttpResponse(socket, 204, "No Content", "text/plain", {},
                         "Access-Control-Allow-Methods: POST, GET, OPTIONS, DELETE\r\n"
                         "Access-Control-Allow-Headers: Content-Type, Accept, Mcp-Session-Id, MCP-Protocol-Version\r\n");
        return;
    }

    if (method == "GET" && (path == "/health" || path == "/")) {
        const json health = {
            {"status", "ok"},
            {"server", "lumora-editor"},
            {"version", version::kString},
            {"protocolVersion", kProtocolVersion},
            {"port", port()},
            {"endpoint", endpointUrl().toStdString()},
        };
        sendHttpResponse(socket, 200, "OK", "application/json", QByteArray::fromStdString(health.dump()));
        return;
    }

    if (path != "/mcp" && path != "/") {
        sendHttpResponse(socket, 404, "Not Found", "application/json", R"({"error":"not found"})");
        return;
    }

    if (method == "DELETE") {
        sendHttpResponse(socket, 204, "No Content", "text/plain", {});
        return;
    }
    if (method == "GET") {
        sendHttpResponse(socket, 405, "Method Not Allowed", "application/json",
                         R"({"error":"use HTTP POST with JSON-RPC 2.0 on /mcp"})", "Allow: POST, OPTIONS, DELETE\r\n");
        return;
    }
    if (method != "POST") {
        sendHttpResponse(socket, 405, "Method Not Allowed", "application/json", R"({"error":"method not allowed"})");
        return;
    }

    json parsed;
    try {
        parsed = json::parse(body.begin(), body.end());
    } catch (const std::exception& e) {
        const json err = makeJsonRpcError(nullptr, -32700, std::string("Parse error: ") + e.what());
        sendHttpResponse(socket, 400, "Bad Request", "application/json", QByteArray::fromStdString(err.dump()));
        return;
    }

    const QByteArray sessionHeader = QByteArray("Mcp-Session-Id: ") + sessionId_.toUtf8() + "\r\n";

    if (parsed.is_array()) {
        json responses = json::array();
        for (const json& item : parsed) {
            json resp = handleJsonRpc(item);
            if (!resp.is_null()) responses.push_back(std::move(resp));
        }
        if (responses.empty()) {
            sendHttpResponse(socket, 202, "Accepted", "application/json", {}, sessionHeader);
        } else {
            sendHttpResponse(socket, 200, "OK", "application/json", QByteArray::fromStdString(responses.dump()),
                             sessionHeader);
        }
        return;
    }

    const json response = handleJsonRpc(parsed);
    if (response.is_null()) {
        sendHttpResponse(socket, 202, "Accepted", "application/json", {}, sessionHeader);
        return;
    }
    sendHttpResponse(socket, 200, "OK", "application/json", QByteArray::fromStdString(response.dump()), sessionHeader);
}

void McpServer::sendHttpResponse(QTcpSocket* socket, int statusCode, const QByteArray& reason,
                                 const QByteArray& contentType, const QByteArray& body,
                                 const QByteArray& extraHeaders) {
    QByteArray out;
    out.append("HTTP/1.1 ");
    out.append(QByteArray::number(statusCode));
    out.append(' ');
    out.append(reason);
    out.append("\r\n");
    out.append("Content-Type: ");
    out.append(contentType);
    out.append("\r\n");
    out.append("Content-Length: ");
    out.append(QByteArray::number(body.size()));
    out.append("\r\n");
    out.append("Access-Control-Allow-Origin: *\r\n");
    out.append("Connection: close\r\n");
    if (!extraHeaders.isEmpty()) out.append(extraHeaders);
    out.append("\r\n");
    out.append(body);
    socket->write(out);
    socket->flush();
    socket->disconnectFromHost();
}

json McpServer::handleJsonRpc(const json& request) {
    if (!request.is_object()) return makeJsonRpcError(nullptr, -32600, "Invalid Request");
    const bool hasId = request.contains("id");
    const json id = hasId ? request["id"] : json(nullptr);
    if (!request.contains("method") || !request["method"].is_string()) {
        return hasId ? makeJsonRpcError(id, -32600, "Missing method") : json(nullptr);
    }
    const std::string method = request["method"].get<std::string>();
    const json params = request.contains("params") && request["params"].is_object() ? request["params"] : json::object();

    // Notifications do not expect a response.
    if (!hasId || method.starts_with("notifications/")) {
        return nullptr;
    }

    if (method == "initialize") {
        return json{
            {"jsonrpc", "2.0"},
            {"id", id},
            {"result",
             {{"protocolVersion", kProtocolVersion},
              {"capabilities",
               {{"tools", {{"listChanged", false}}},
                {"resources", {{"subscribe", false}, {"listChanged", false}}}}},
              {"serverInfo", {{"name", "lumora-editor"}, {"version", version::kString}}}}},
        };
    }
    if (method == "ping") {
        return json{{"jsonrpc", "2.0"}, {"id", id}, {"result", json::object()}};
    }
    if (method == "tools/list") {
        return json{{"jsonrpc", "2.0"}, {"id", id}, {"result", {{"tools", toolDefinitions()}}}};
    }
    if (method == "tools/call") {
        const std::string toolName = params.value("name", std::string{});
        const json args = params.contains("arguments") && params["arguments"].is_object() ? params["arguments"] : json::object();
        if (toolName.empty()) return makeJsonRpcError(id, -32602, "Missing tool name");
        return json{{"jsonrpc", "2.0"}, {"id", id}, {"result", callTool(toolName, args)}};
    }
    if (method == "resources/list") {
        return json{{"jsonrpc", "2.0"}, {"id", id}, {"result", {{"resources", resourceDefinitions()}}}};
    }
    if (method == "resources/read") {
        const std::string uri = params.value("uri", std::string{});
        if (uri.empty()) return makeJsonRpcError(id, -32602, "Missing resource uri");
        const json contents = readResource(uri);
        if (contents.is_null()) return makeJsonRpcError(id, -32002, "Resource not found: " + uri);
        return json{{"jsonrpc", "2.0"}, {"id", id}, {"result", {{"contents", contents}}}};
    }
    return makeJsonRpcError(id, -32601, "Method not found: " + method);
}

json McpServer::toolDefinitions() const {
    auto tool = [](const char* name, const char* description, json properties, json required = json::array()) {
        return json{
            {"name", name},
            {"description", description},
            {"inputSchema",
             {{"type", "object"}, {"properties", std::move(properties)}, {"required", std::move(required)}}},
        };
    };
    const json vec3Schema = {{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 3}, {"maxItems", 3}};
    return json::array({
        tool("get_editor_status",
             "Return current Lumora Editor state: project name/root, active scene, play mode, selection, collab status, and MCP port.",
             json::object()),
        tool("list_entities", "List all entities in the active scene with UUID, name, parent, transform, and component IDs.",
             json::object()),
        tool("get_entity", "Inspect all components and field values of a single entity (by uuid or name).",
             {{"uuid", {{"type", "string"}}}, {"name", {{"type", "string"}}}}),
        tool("create_entity",
             "Create a new entity in the active scene (undoable). Supports optional primitive presets and initial transform.",
             {{"name", {{"type", "string"}, {"description", "Entity display name"}}},
              {"parent", {{"type", "string"}, {"description", "Optional parent entity UUID or name"}}},
              {"primitive",
               {{"type", "string"},
                {"enum", {"empty", "cube", "sphere", "plane", "cylinder", "light", "point_light", "camera", "reflection_probe"}}}},
              {"position", vec3Schema},
              {"rotationDeg", vec3Schema},
              {"scale", vec3Schema}}),
        tool("delete_entity", "Delete an entity (and its children) by uuid or name (undoable).",
             {{"uuid", {{"type", "string"}}}, {"name", {{"type", "string"}}}}),
        tool("rename_entity", "Rename an entity by uuid or current name (undoable).",
             {{"uuid", {{"type", "string"}}}, {"name", {{"type", "string"}}}, {"newName", {{"type", "string"}}}},
             {"newName"}),
        tool("set_transform", "Set position, rotationDeg, and/or scale on an entity (undoable).",
             {{"uuid", {{"type", "string"}}},
              {"name", {{"type", "string"}}},
              {"position", vec3Schema},
              {"rotationDeg", vec3Schema},
              {"scale", vec3Schema}}),
        tool("list_component_types",
             "Return the full ComponentRegistry schema (component IDs, labels, field names, types, ranges, enum labels).",
             json::object()),
        tool("add_component", "Add a registered component (by component ID) to an entity (undoable).",
             {{"uuid", {{"type", "string"}}},
              {"name", {{"type", "string"}}},
              {"component", {{"type", "string"}}}},
             {"component"}),
        tool("remove_component", "Remove a removable component (by component ID) from an entity (undoable).",
             {{"uuid", {{"type", "string"}}},
              {"name", {{"type", "string"}}},
              {"component", {{"type", "string"}}}},
             {"component"}),
        tool("set_component_field",
             "Set a reflected field value on an entity's component (undoable). Use list_component_types for valid IDs.",
             {{"uuid", {{"type", "string"}}},
              {"name", {{"type", "string"}}},
              {"component", {{"type", "string"}}},
              {"field", {{"type", "string"}}},
              {"value", {{"description", "Value matching the field type (bool, number, [x,y,z], string, or enum label/index)"}}}},
             {"component", "field", "value"}),
        tool("select_entities", "Select entities by UUID or name in the editor (empty list clears selection).",
             {{"uuids", {{"type", "array"}, {"items", {{"type", "string"}}}}},
              {"names", {{"type", "array"}, {"items", {{"type", "string"}}}}}}),
        tool("get_environment", "Get the active scene's environment settings (sky, fog, exposure, bloom, clouds).",
             json::object()),
        tool("set_environment", "Modify scene environment settings (sky, fog, exposure, bloom, etc.) (undoable).",
             {{"ambientIntensity", {{"type", "number"}}},
              {"exposure", {{"type", "number"}}},
              {"bloomIntensity", {{"type", "number"}}},
              {"fogDensity", {{"type", "number"}}},
              {"skyZenithColor", vec3Schema},
              {"skyHorizonColor", vec3Schema},
              {"groundColor", vec3Schema},
              {"fogColor", vec3Schema},
              {"cloudCoverage", {{"type", "number"}}}}),
        tool("save_scene", "Save the current scene to disk.", json::object()),
        tool("set_play_mode", "Control editor play mode: play, pause, or stop.",
             {{"mode", {{"type", "string"}, {"enum", {"play", "pause", "stop"}}}}}, {"mode"}),
        tool("list_project_files", "List files inside the project directory (optionally under a relative subfolder).",
             {{"subdir", {{"type", "string"}}}, {"extension", {{"type", "string"}}}}),
        tool("read_project_file", "Read a UTF-8 text file relative to the project root (e.g. Scripts/Player.pluto).",
             {{"path", {{"type", "string"}}}}, {"path"}),
        tool("write_project_file", "Create or overwrite a UTF-8 text file relative to the project root.",
             {{"path", {{"type", "string"}}}, {"content", {{"type", "string"}}}}, {"path", "content"}),
        tool("analyze_pluto",
             "Run Lumora's Pluto type checker (strict or nonstrict) on inline source or a project script file.",
             {{"path", {{"type", "string"}}},
              {"source", {{"type", "string"}}},
              {"strict", {{"type", "boolean"}}}}),
        tool("get_console_logs", "Fetch recent editor/runtime console log entries.",
             {{"limit", {{"type", "integer"}}},
              {"minLevel", {{"type", "string"}, {"enum", {"trace", "debug", "info", "warn", "error", "fatal"}}}}}),
        tool("capture_viewport",
             "Capture the current 3D editor viewport as a PNG image so the AI agent can visually inspect lighting, reflections, and layout.",
             {{"width", {{"type", "integer"}, {"minimum", 64}, {"maximum", 1920}, {"description", "Capture width in pixels (default 640)"}}},
              {"height", {{"type", "integer"}, {"minimum", 64}, {"maximum", 1080}, {"description", "Capture height in pixels (default 360)"}}}}),
        tool("set_camera",
             "Move and aim the editor viewport camera to explicit world coordinates.",
             {{"position", vec3Schema}, {"lookAt", vec3Schema}}),
        tool("focus_camera",
             "Frame an entity in the editor viewport camera so capture_viewport can inspect it up close.",
             {{"uuid", {{"type", "string"}}},
              {"name", {{"type", "string"}}},
              {"distance", {{"type", "number"}, {"minimum", 0.2}, {"description", "Optional camera distance from the entity"}}}}),
        tool("create_material",
             "Create or overwrite a .lmat PBR material file and optionally assign it to an entity (undoable).",
             {{"path", {{"type", "string"}, {"description", "Relative path such as Content/Materials/Chrome.lmat"}}},
              {"baseColor", vec3Schema},
              {"metallic", {{"type", "number"}, {"minimum", 0.0}, {"maximum", 1.0}}},
              {"roughness", {{"type", "number"}, {"minimum", 0.02}, {"maximum", 1.0}}},
              {"emissive", vec3Schema},
              {"emissiveStrength", {{"type", "number"}, {"minimum", 0.0}}},
              {"opacity", {{"type", "number"}, {"minimum", 0.0}, {"maximum", 1.0}}},
              {"doubleSided", {{"type", "boolean"}}},
              {"assignTo", {{"type", "string"}, {"description", "Optional entity UUID or name to assign this material to"}}}},
             {"path"}),
        tool("set_material_field",
             "Update a property on an existing .lmat material file and reload it live.",
             {{"path", {{"type", "string"}}},
              {"field", {{"type", "string"}}},
              {"value", {{"description", "New value matching the material property type"}}}},
             {"path", "field", "value"}),
        tool("run_pluto_console",
             "Execute a Pluto snippet inside the active Play Mode simulation.",
             {{"code", {{"type", "string"}}}},
             {"code"}),
    });
}

json McpServer::callTool(const std::string& name, const json& args) {
    Scene* scene = ctx_.scene();

    if (name == "get_editor_status") {
        json selection = json::array();
        for (const Uuid& id : ctx_.selection()) selection.push_back(id.toString());
        return makeToolResult(json{
            {"engine", version::kEngineName},
            {"version", version::kString},
            {"projectName", cb_.projectName ? cb_.projectName().toStdString() : std::string{}},
            {"projectRoot", cb_.projectRoot ? cb_.projectRoot().generic_string() : std::string{}},
            {"scenePath", cb_.scenePath ? cb_.scenePath().toStdString() : std::string{}},
            {"sceneName", scene ? scene->name() : std::string{}},
            {"entityCount", scene ? scene->entityCount() : 0u},
            {"playing", cb_.isPlaying ? cb_.isPlaying() : ctx_.isPlaying()},
            {"paused", cb_.isPaused ? cb_.isPaused() : false},
            {"inCollabSession", cb_.inCollabSession ? cb_.inCollabSession() : false},
            {"dirty", ctx_.isDirty()},
            {"selection", std::move(selection)},
            {"mcpPort", port()},
            {"mcpEndpoint", endpointUrl().toStdString()},
        });
    }

    if (name == "list_entities") {
        if (scene == nullptr) return makeToolError("no scene loaded");
        json list = json::array();
        scene->forEachDepthFirst([&](entt::entity e, int) { list.push_back(serializeEntitySummary(*scene, e)); });
        return makeToolResult(json{{"count", list.size()}, {"entities", std::move(list)}});
    }

    if (name == "get_entity") {
        if (scene == nullptr) return makeToolError("no scene loaded");
        const entt::entity e = resolveEntity(*scene, args);
        if (e == entt::null) return makeToolError("entity not found");
        return makeToolResult(serializeEntityFull(*scene, e));
    }

    if (name == "create_entity") {
        if (scene == nullptr) return makeToolError("no scene loaded");
        const std::string entityName = args.value("name", std::string("Entity"));
        const std::string primitive = args.value("primitive", std::string("empty"));
        entt::entity parent = entt::null;
        if (args.contains("parent") && args["parent"].is_string()) {
            const std::string p = args["parent"].get<std::string>();
            if (auto pid = Uuid::parse(p)) parent = scene->findByUuid(*pid);
            if (parent == entt::null) {
                scene->forEachDepthFirst([&](entt::entity cand, int) {
                    if (parent == entt::null && scene->nameOf(cand) == p) parent = cand;
                });
            }
        }
        const auto pos = args.contains("position") ? jsonToVec3(args["position"]) : std::nullopt;
        const auto rot = args.contains("rotationDeg") ? jsonToVec3(args["rotationDeg"]) : std::nullopt;
        const auto scl = args.contains("scale") ? jsonToVec3(args["scale"]) : std::nullopt;

        const entt::entity created = ctx_.createEntity(
            QString::fromStdString(entityName),
            [&](Scene& s, entt::entity e) {
                if (parent != entt::null && s.isValid(parent)) s.setParent(e, parent);
                auto& tr = s.registry().get<TransformComponent>(e);
                if (pos) tr.position = *pos;
                if (rot) tr.rotationDeg = *rot;
                if (scl) tr.scale = *scl;
                if (primitive == "cube") {
                    s.registry().emplace<MeshRendererComponent>(e).mesh = MeshPrimitive::Cube;
                } else if (primitive == "sphere") {
                    s.registry().emplace<MeshRendererComponent>(e).mesh = MeshPrimitive::Sphere;
                } else if (primitive == "plane") {
                    s.registry().emplace<MeshRendererComponent>(e).mesh = MeshPrimitive::Plane;
                } else if (primitive == "cylinder") {
                    s.registry().emplace<MeshRendererComponent>(e).mesh = MeshPrimitive::Cylinder;
                } else if (primitive == "capsule") {
                    s.registry().emplace<MeshRendererComponent>(e).mesh = MeshPrimitive::Capsule;
                } else if (primitive == "light") {
                    s.registry().emplace<LightComponent>(e);
                } else if (primitive == "point_light") {
                    auto& l = s.registry().emplace<LightComponent>(e);
                    l.type = LightType::Point;
                } else if (primitive == "camera") {
                    s.registry().emplace<CameraComponent>(e);
                } else if (primitive == "reflection_probe") {
                    s.registry().emplace<ReflectionProbeComponent>(e);
                }
            },
            false);
        if (created == entt::null) return makeToolError("failed to create entity");
        return makeToolResult(serializeEntityFull(*scene, created));
    }

    if (name == "delete_entity") {
        if (scene == nullptr) return makeToolError("no scene loaded");
        const entt::entity e = resolveEntity(*scene, args);
        if (e == entt::null) return makeToolError("entity not found");
        const Uuid id = scene->uuidOf(e);
        const std::string deletedName = scene->nameOf(e);
        ctx_.edit(QStringLiteral("Delete %1").arg(QString::fromStdString(deletedName)), [id](Scene& s) {
            if (const entt::entity target = s.findByUuid(id); target != entt::null) s.destroyEntity(target);
        });
        if (ctx_.isSelected(id)) ctx_.clearSelection();
        return makeToolResult(json{{"deleted", id.toString()}, {"name", deletedName}});
    }

    if (name == "rename_entity") {
        if (scene == nullptr) return makeToolError("no scene loaded");
        const entt::entity e = resolveEntity(*scene, args);
        if (e == entt::null) return makeToolError("entity not found");
        const std::string newName = args.value("newName", std::string{});
        if (newName.empty()) return makeToolError("newName must not be empty");
        const Uuid id = scene->uuidOf(e);
        ctx_.renameEntity(id, QString::fromStdString(newName));
        return makeToolResult(json{{"uuid", id.toString()}, {"name", scene->nameOf(e)}});
    }

    if (name == "set_transform") {
        if (scene == nullptr) return makeToolError("no scene loaded");
        const entt::entity e = resolveEntity(*scene, args);
        if (e == entt::null) return makeToolError("entity not found");
        const Uuid id = scene->uuidOf(e);
        const TransformComponent before = scene->registry().get<TransformComponent>(e);
        auto& tr = scene->registry().get<TransformComponent>(e);
        if (args.contains("position")) {
            if (auto v = jsonToVec3(args["position"])) tr.position = *v;
            else return makeToolError("invalid position");
        }
        if (args.contains("rotationDeg")) {
            if (auto v = jsonToVec3(args["rotationDeg"])) tr.rotationDeg = *v;
            else return makeToolError("invalid rotationDeg");
        }
        if (args.contains("scale")) {
            if (auto v = jsonToVec3(args["scale"])) tr.scale = *v;
            else return makeToolError("invalid scale");
        }
        scene->updateWorldTransforms();
        ctx_.commitTransform(id, QStringLiteral("Set Transform (MCP)"), before);
        ctx_.notifyValuesChanged(nullptr);
        return makeToolResult(serializeEntitySummary(*scene, e));
    }

    if (name == "list_component_types") {
        json list = json::array();
        for (const ComponentDesc& d : ComponentRegistry::builtin().components()) {
            json fields = json::array();
            for (const FieldDesc& f : d.fields) {
                json fj = {{"id", f.id}, {"label", f.label}, {"kind", fieldKindName(f.kind)}};
                if (f.kind == FieldKind::Float || f.kind == FieldKind::Int) {
                    fj["min"] = f.min;
                    fj["max"] = f.max;
                    fj["step"] = f.step;
                }
                if (f.kind == FieldKind::Enum) fj["enumLabels"] = f.enumLabels;
                fields.push_back(std::move(fj));
            }
            list.push_back(json{
                {"id", d.id},
                {"label", d.label},
                {"category", d.category},
                {"removable", d.removable},
                {"userAddable", d.userAddable},
                {"fields", std::move(fields)},
            });
        }
        return makeToolResult(json{{"components", std::move(list)}});
    }

    if (name == "add_component") {
        if (scene == nullptr) return makeToolError("no scene loaded");
        const entt::entity e = resolveEntity(*scene, args);
        if (e == entt::null) return makeToolError("entity not found");
        const std::string compId = args.value("component", std::string{});
        const ComponentDesc* desc = ComponentRegistry::builtin().find(compId);
        if (desc == nullptr) return makeToolError("unknown component: " + compId);
        ctx_.addComponent(scene->uuidOf(e), *desc);
        return makeToolResult(serializeEntityFull(*scene, e));
    }

    if (name == "remove_component") {
        if (scene == nullptr) return makeToolError("no scene loaded");
        const entt::entity e = resolveEntity(*scene, args);
        if (e == entt::null) return makeToolError("entity not found");
        const std::string compId = args.value("component", std::string{});
        const ComponentDesc* desc = ComponentRegistry::builtin().find(compId);
        if (desc == nullptr) return makeToolError("unknown component: " + compId);
        if (!desc->removable) return makeToolError("component is not removable: " + compId);
        ctx_.removeComponent(scene->uuidOf(e), *desc);
        return makeToolResult(serializeEntityFull(*scene, e));
    }

    if (name == "set_component_field") {
        if (scene == nullptr) return makeToolError("no scene loaded");
        const entt::entity e = resolveEntity(*scene, args);
        if (e == entt::null) return makeToolError("entity not found");
        const std::string compId = args.value("component", std::string{});
        const std::string fieldId = args.value("field", std::string{});
        const ComponentDesc* desc = ComponentRegistry::builtin().find(compId);
        if (desc == nullptr) return makeToolError("unknown component: " + compId);
        if (!desc->has(scene->registry(), e)) return makeToolError("entity does not have component: " + compId);
        const FieldDesc* field = nullptr;
        for (const FieldDesc& f : desc->fields) {
            if (f.id == fieldId) {
                field = &f;
                break;
            }
        }
        if (field == nullptr) return makeToolError("unknown field '" + fieldId + "' on component " + compId);
        std::string parseErr;
        auto val = jsonToFieldValue(*field, args["value"], parseErr);
        if (!val) return makeToolError("invalid value for " + compId + "." + fieldId + ": " + parseErr);
        ctx_.setField(scene->uuidOf(e), *desc, *field, *val);
        scene->updateWorldTransforms();
        return makeToolResult(serializeEntityFull(*scene, e));
    }

    if (name == "select_entities") {
        if (scene == nullptr) return makeToolError("no scene loaded");
        std::vector<Uuid> ids;
        if (args.contains("uuids") && args["uuids"].is_array()) {
            for (const json& item : args["uuids"]) {
                if (!item.is_string()) continue;
                if (auto id = Uuid::parse(item.get<std::string>()); id && scene->findByUuid(*id) != entt::null) {
                    ids.push_back(*id);
                }
            }
        }
        if (args.contains("names") && args["names"].is_array()) {
            for (const json& item : args["names"]) {
                if (!item.is_string()) continue;
                const std::string target = item.get<std::string>();
                entt::entity found = entt::null;
                scene->forEachDepthFirst([&](entt::entity e, int) {
                    if (found == entt::null && scene->nameOf(e) == target) found = e;
                });
                if (found != entt::null) ids.push_back(scene->uuidOf(found));
            }
        }
        ctx_.setSelection(ids);
        json out = json::array();
        for (const Uuid& id : ctx_.selection()) out.push_back(id.toString());
        return makeToolResult(json{{"selected", std::move(out)}});
    }

    if (name == "get_environment") {
        if (scene == nullptr) return makeToolError("no scene loaded");
        const auto doc = SceneSerializer::toJson(*scene);
        return makeToolResult(doc.contains("environment") ? doc["environment"] : json::object());
    }

    if (name == "set_environment") {
        if (scene == nullptr) return makeToolError("no scene loaded");
        ctx_.setEnvironment(QStringLiteral("Environment (MCP)"), [&](EnvironmentSettings& env) {
            if (args.contains("ambientIntensity") && args["ambientIntensity"].is_number())
                env.ambientIntensity = args["ambientIntensity"].get<float>();
            if (args.contains("exposure") && args["exposure"].is_number())
                env.exposure = args["exposure"].get<float>();
            if (args.contains("bloomIntensity") && args["bloomIntensity"].is_number())
                env.bloomIntensity = args["bloomIntensity"].get<float>();
            if (args.contains("fogDensity") && args["fogDensity"].is_number())
                env.fogDensity = args["fogDensity"].get<float>();
            if (args.contains("cloudCoverage") && args["cloudCoverage"].is_number())
                env.cloudCoverage = args["cloudCoverage"].get<float>();
            if (args.contains("skyZenithColor")) {
                if (auto c = jsonToVec3(args["skyZenithColor"])) env.skyZenithColor = *c;
            }
            if (args.contains("skyHorizonColor")) {
                if (auto c = jsonToVec3(args["skyHorizonColor"])) env.skyHorizonColor = *c;
            }
            if (args.contains("groundColor")) {
                if (auto c = jsonToVec3(args["groundColor"])) env.groundColor = *c;
            }
            if (args.contains("fogColor")) {
                if (auto c = jsonToVec3(args["fogColor"])) env.fogColor = *c;
            }
        });
        const auto doc = SceneSerializer::toJson(*scene);
        return makeToolResult(doc.contains("environment") ? doc["environment"] : json::object());
    }

    if (name == "save_scene") {
        if (!cb_.saveScene) return makeToolError("save_scene callback unavailable");
        const bool ok = cb_.saveScene();
        return makeToolResult(json{{"saved", ok}, {"scenePath", cb_.scenePath ? cb_.scenePath().toStdString() : std::string{}}}, !ok);
    }

    if (name == "set_play_mode") {
        const std::string mode = args.value("mode", std::string{});
        if (mode == "play") {
            if (cb_.play) cb_.play();
        } else if (mode == "pause") {
            if (cb_.togglePause) cb_.togglePause();
        } else if (mode == "stop") {
            if (cb_.stop) cb_.stop();
        } else {
            return makeToolError("mode must be 'play', 'pause', or 'stop'");
        }
        return makeToolResult(json{
            {"playing", cb_.isPlaying ? cb_.isPlaying() : ctx_.isPlaying()},
            {"paused", cb_.isPaused ? cb_.isPaused() : false},
        });
    }

    if (name == "list_project_files") {
        if (!cb_.projectRoot) return makeToolError("project root unavailable");
        const std::filesystem::path root = cb_.projectRoot();
        std::filesystem::path base = root;
        if (args.contains("subdir") && args["subdir"].is_string() && !args["subdir"].get<std::string>().empty()) {
            std::string err;
            auto safe = resolveSafeProjectPath(root, args["subdir"].get<std::string>(), err);
            if (!safe) return makeToolError(err);
            base = *safe;
        }
        const std::string extFilter = args.value("extension", std::string{});
        json files = json::array();
        std::error_code ec;
        if (std::filesystem::is_directory(base, ec)) {
            for (auto it = std::filesystem::recursive_directory_iterator(base, ec);
                 !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
                const auto rel = std::filesystem::relative(it->path(), root, ec);
                if (ec) continue;
                const std::string relStr = rel.generic_string();
                if (relStr.starts_with(".git") || relStr.starts_with("Saved/")) {
                    if (it->is_directory(ec)) it.disable_recursion_pending();
                    continue;
                }
                if (!it->is_regular_file(ec)) continue;
                if (!extFilter.empty() && it->path().extension().string() != extFilter) continue;
                files.push_back(relStr);
                if (files.size() >= 1000) break;
            }
        }
        return makeToolResult(json{{"count", files.size()}, {"files", std::move(files)}});
    }

    if (name == "read_project_file") {
        if (!cb_.projectRoot) return makeToolError("project root unavailable");
        std::string err;
        auto safe = resolveSafeProjectPath(cb_.projectRoot(), args.value("path", std::string{}), err);
        if (!safe) return makeToolError(err);
        auto text = fs::readTextFile(*safe);
        if (!text) return makeToolError(text.error().message);
        return makeToolResult(json{{"path", args["path"]}, {"content", *text}});
    }

    if (name == "write_project_file") {
        if (!cb_.projectRoot) return makeToolError("project root unavailable");
        std::string err;
        auto safe = resolveSafeProjectPath(cb_.projectRoot(), args.value("path", std::string{}), err);
        if (!safe) return makeToolError(err);
        const std::string content = args.value("content", std::string{});
        std::error_code ec;
        std::filesystem::create_directories(safe->parent_path(), ec);
        if (auto written = fs::writeTextFileAtomic(*safe, content); !written) {
            return makeToolError(written.error().message);
        }
        return makeToolResult(json{{"path", args["path"]}, {"bytes", content.size()}});
    }

    if (name == "analyze_pluto") {
        std::string source;
        std::string moduleName = "Script.pluto";
        if (args.contains("source") && args["source"].is_string()) {
            source = args["source"].get<std::string>();
        } else if (args.contains("path") && args["path"].is_string()) {
            if (!cb_.projectRoot) return makeToolError("project root unavailable");
            std::string err;
            auto safe = resolveSafeProjectPath(cb_.projectRoot(), args["path"].get<std::string>(), err);
            if (!safe) return makeToolError(err);
            auto text = fs::readTextFile(*safe);
            if (!text) return makeToolError(text.error().message);
            source = *text;
            moduleName = args["path"].get<std::string>();
        } else {
            return makeToolError("provide either 'source' or 'path'");
        }
        if (args.value("strict", false) && !source.starts_with("--!")) {
            source = "--!strict\n" + source;
        }
        PlutoAnalyzer analyzer;
        if (cb_.projectRoot) analyzer.setProjectRoot(cb_.projectRoot());
        const auto diags = analyzer.analyze(moduleName, source);
        json out = json::array();
        for (const PlutoDiagnostic& d : diags) {
            out.push_back(json{
                {"line", d.line},
                {"column", d.column},
                {"endLine", d.endLine},
                {"endColumn", d.endColumn},
                {"severity", d.isError ? "error" : "warning"},
                {"code", d.code},
                {"message", d.message},
            });
        }
        return makeToolResult(json{{"count", out.size()}, {"diagnostics", std::move(out)}});
    }

    if (name == "get_console_logs") {
        if (cb_.logBridge == nullptr) return makeToolResult(json{{"logs", json::array()}});
        const int limit = std::clamp(args.value("limit", 100), 1, 1000);
        const LogLevel minLevel = parseLogLevel(args.value("minLevel", std::string("info")));
        const auto history = cb_.logBridge->history();
        json logs = json::array();
        for (auto it = history.rbegin(); it != history.rend() && static_cast<int>(logs.size()) < limit; ++it) {
            if (static_cast<int>(it->level) < static_cast<int>(minLevel)) continue;
            logs.push_back(json{
                {"time", it->time.toString(Qt::ISODateWithMs).toStdString()},
                {"level", logLevelName(it->level)},
                {"category", it->category.toStdString()},
                {"text", it->text.toStdString()},
            });
        }
        std::reverse(logs.begin(), logs.end());
        return makeToolResult(json{{"count", logs.size()}, {"logs", std::move(logs)}});
    }

    if (name == "capture_viewport") {
        if (!cb_.captureViewportPng) return makeToolError("viewport capture is unavailable");
        const int w = std::clamp(args.value("width", 640), 64, 1920);
        const int h = std::clamp(args.value("height", 360), 64, 1080);
        const QByteArray png = cb_.captureViewportPng(w, h);
        if (png.isEmpty()) return makeToolError("viewport capture produced an empty image");
        const std::string b64 = png.toBase64().toStdString();
        const json summary = {{"width", w}, {"height", h}, {"bytes", png.size()}};
        return json{
            {"content",
             json::array({
                 json{{"type", "image"}, {"data", b64}, {"mimeType", "image/png"}},
                 json{{"type", "text"}, {"text", summary.dump(2)}},
             })},
            {"isError", false},
        };
    }

    if (name == "set_camera") {
        if (!cb_.setCamera) return makeToolError("camera control is unavailable");
        const auto pos = args.contains("position") ? jsonToVec3(args["position"]) : std::nullopt;
        const auto target = args.contains("lookAt") ? jsonToVec3(args["lookAt"]) : std::nullopt;
        if (!pos && !target) return makeToolError("provide 'position' and/or 'lookAt'");
        glm::vec3 outPos{0.0f}, outTarget{0.0f};
        if (!cb_.setCamera(pos, target, std::nullopt, 0.0f, &outPos, &outTarget)) {
            return makeToolError("failed to update camera");
        }
        return makeToolResult(json{{"position", vec3ToJson(outPos)}, {"lookAt", vec3ToJson(outTarget)}});
    }

    if (name == "focus_camera") {
        if (scene == nullptr) return makeToolError("no scene loaded");
        if (!cb_.setCamera) return makeToolError("camera control is unavailable");
        const entt::entity e = resolveEntity(*scene, args);
        if (e == entt::null) return makeToolError("entity not found");
        const float distance = std::max(0.2f, args.value("distance", 0.0f));
        glm::vec3 outPos{0.0f}, outTarget{0.0f};
        if (!cb_.setCamera(std::nullopt, std::nullopt, scene->uuidOf(e), distance, &outPos, &outTarget)) {
            return makeToolError("failed to focus camera on entity");
        }
        return makeToolResult(json{{"uuid", scene->uuidOf(e).toString()},
                                   {"name", scene->nameOf(e)},
                                   {"position", vec3ToJson(outPos)},
                                   {"lookAt", vec3ToJson(outTarget)}});
    }

    if (name == "create_material") {
        if (!cb_.projectRoot) return makeToolError("project root unavailable");
        std::string relPath = args.value("path", std::string{});
        if (relPath.empty()) return makeToolError("path must not be empty");
        std::ranges::replace(relPath, '\\', '/');
        if (!relPath.contains('/')) relPath = "Content/Materials/" + relPath;
        if (!relPath.ends_with(".lmat")) relPath += ".lmat";
        std::string err;
        auto safe = resolveSafeProjectPath(cb_.projectRoot(), relPath, err);
        if (!safe) return makeToolError(err);

        MaterialAsset mat;
        if (args.contains("baseColor")) {
            if (auto c = jsonToVec3(args["baseColor"])) mat.baseColor = *c;
        }
        if (args.contains("metallic") && args["metallic"].is_number()) mat.metallic = std::clamp(args["metallic"].get<float>(), 0.0f, 1.0f);
        if (args.contains("roughness") && args["roughness"].is_number()) mat.roughness = std::clamp(args["roughness"].get<float>(), 0.02f, 1.0f);
        if (args.contains("emissive")) {
            if (auto c = jsonToVec3(args["emissive"])) mat.emissive = *c;
        }
        if (args.contains("emissiveStrength") && args["emissiveStrength"].is_number()) mat.emissiveStrength = std::max(0.0f, args["emissiveStrength"].get<float>());
        if (args.contains("opacity") && args["opacity"].is_number()) mat.opacity = std::clamp(args["opacity"].get<float>(), 0.0f, 1.0f);
        if (args.contains("doubleSided") && args["doubleSided"].is_boolean()) mat.doubleSided = args["doubleSided"].get<bool>();

        std::error_code ec;
        std::filesystem::create_directories(safe->parent_path(), ec);
        if (auto saved = saveMaterial(mat, *safe); !saved) return makeToolError(saved.error().message);
        if (cb_.onMaterialWritten) cb_.onMaterialWritten(QString::fromStdString(relPath));

        std::string assignedUuid;
        if (scene != nullptr && args.contains("assignTo") && args["assignTo"].is_string()) {
            json lookup = {{"uuid", args["assignTo"]}, {"name", args["assignTo"]}};
            const entt::entity e = resolveEntity(*scene, lookup);
            if (e == entt::null) return makeToolError("created material, but assignTo entity not found");
            const Uuid id = scene->uuidOf(e);
            assignedUuid = id.toString();
            ctx_.edit(QStringLiteral("Assign Material"), [id, relPath](Scene& s) {
                if (const entt::entity target = s.findByUuid(id); target != entt::null) {
                    if (!s.registry().all_of<MeshRendererComponent>(target)) {
                        s.registry().emplace<MeshRendererComponent>(target);
                    }
                    s.registry().get<MeshRendererComponent>(target).material = relPath;
                }
            });
        }
        return makeToolResult(json{{"path", relPath}, {"assignedTo", assignedUuid}});
    }

    if (name == "set_material_field") {
        if (!cb_.projectRoot) return makeToolError("project root unavailable");
        std::string relPath = args.value("path", std::string{});
        std::string err;
        auto safe = resolveSafeProjectPath(cb_.projectRoot(), relPath, err);
        if (!safe) return makeToolError(err);
        auto loaded = loadMaterial(*safe);
        if (!loaded) return makeToolError(loaded.error().message);
        MaterialAsset mat = *loaded;
        const std::string field = args.value("field", std::string{});
        const json& val = args["value"];
        bool matched = true;
        if (field == "baseColor") {
            if (auto c = jsonToVec3(val)) mat.baseColor = *c;
            else return makeToolError("expected [r, g, b]");
        } else if (field == "metallic" && val.is_number()) {
            mat.metallic = std::clamp(val.get<float>(), 0.0f, 1.0f);
        } else if (field == "roughness" && val.is_number()) {
            mat.roughness = std::clamp(val.get<float>(), 0.02f, 1.0f);
        } else if (field == "emissive") {
            if (auto c = jsonToVec3(val)) mat.emissive = *c;
            else return makeToolError("expected [r, g, b]");
        } else if (field == "emissiveStrength" && val.is_number()) {
            mat.emissiveStrength = std::max(0.0f, val.get<float>());
        } else if (field == "opacity" && val.is_number()) {
            mat.opacity = std::clamp(val.get<float>(), 0.0f, 1.0f);
        } else if (field == "doubleSided" && val.is_boolean()) {
            mat.doubleSided = val.get<bool>();
        } else if (field == "clearcoat" && val.is_number()) {
            mat.clearcoat = std::clamp(val.get<float>(), 0.0f, 1.0f);
        } else if (field == "ior" && val.is_number()) {
            mat.ior = std::clamp(val.get<float>(), 1.0f, 3.0f);
        } else if (field == "transmission" && val.is_number()) {
            mat.transmission = std::clamp(val.get<float>(), 0.0f, 1.0f);
        } else if (field == "dirtAmount" && val.is_number()) {
            mat.dirtAmount = std::clamp(val.get<float>(), 0.0f, 1.0f);
        } else {
            matched = false;
        }
        if (!matched) return makeToolError("unsupported material field or invalid value type: " + field);
        if (auto saved = saveMaterial(mat, *safe); !saved) return makeToolError(saved.error().message);
        if (cb_.onMaterialWritten) cb_.onMaterialWritten(QString::fromStdString(relPath));
        return makeToolResult(json{{"path", relPath}, {"field", field}, {"updated", true}});
    }

    if (name == "run_pluto_console") {
        const std::string code = args.value("code", std::string{});
        if (code.empty()) return makeToolError("code must not be empty");
        if (!cb_.runPlutoConsole) return makeToolError("Pluto console is unavailable");
        std::string err;
        if (!cb_.runPlutoConsole(code, err)) return makeToolError(err.empty() ? "Pluto execution failed" : err);
        return makeToolResult(json{{"ok", true}});
    }

    return makeToolError("unknown tool: " + name);
}

json McpServer::resourceDefinitions() const {
    return json::array({
        json{{"uri", "lumora://scene"},
             {"name", "Active Scene JSON"},
             {"description", "Full serialized JSON document of the active Lumora scene."},
             {"mimeType", "application/json"}},
        json{{"uri", "lumora://selection"},
             {"name", "Current Selection"},
             {"description", "Entities currently selected in the Lumora Editor."},
             {"mimeType", "application/json"}},
        json{{"uri", "lumora://components"},
             {"name", "Component Registry Schema"},
             {"description", "All built-in Lumora components and their reflected fields."},
             {"mimeType", "application/json"}},
        json{{"uri", "lumora://logs"},
             {"name", "Editor Console Logs"},
             {"description", "Recent Lumora engine and script log entries."},
             {"mimeType", "application/json"}},
    });
}

json McpServer::readResource(const std::string& uri) {
    Scene* scene = ctx_.scene();
    auto wrap = [&](const json& data) {
        return json::array({json{{"uri", uri}, {"mimeType", "application/json"}, {"text", data.dump(2)}}});
    };
    if (uri == "lumora://scene") {
        if (scene == nullptr) return wrap(json{{"error", "no scene loaded"}});
        return wrap(SceneSerializer::toJson(*scene));
    }
    if (uri == "lumora://selection") {
        json list = json::array();
        if (scene != nullptr) {
            for (const Uuid& id : ctx_.selection()) {
                if (const entt::entity e = scene->findByUuid(id); e != entt::null) {
                    list.push_back(serializeEntityFull(*scene, e));
                }
            }
        }
        return wrap(json{{"selection", std::move(list)}});
    }
    if (uri == "lumora://components") {
        json list = json::array();
        for (const ComponentDesc& d : ComponentRegistry::builtin().components()) {
            json fields = json::array();
            for (const FieldDesc& f : d.fields) fields.push_back({{"id", f.id}, {"kind", fieldKindName(f.kind)}});
            list.push_back({{"id", d.id}, {"label", d.label}, {"fields", std::move(fields)}});
        }
        return wrap(json{{"components", std::move(list)}});
    }
    if (uri == "lumora://logs") {
        json logs = json::array();
        if (cb_.logBridge != nullptr) {
            const auto history = cb_.logBridge->history();
            const std::size_t start = history.size() > 100 ? history.size() - 100 : 0;
            for (std::size_t i = start; i < history.size(); ++i) {
                logs.push_back({{"level", logLevelName(history[i].level)},
                                {"category", history[i].category.toStdString()},
                                {"text", history[i].text.toStdString()}});
            }
        }
        return wrap(json{{"logs", std::move(logs)}});
    }
    return nullptr;
}

} // namespace lumora::editor

