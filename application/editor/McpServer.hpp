#pragma once

#include "common/ModuleExport.hpp"

#include "core/Uuid.hpp"

#include <glm/vec3.hpp>
#include <nlohmann/json_fwd.hpp>

#include <QHash>
#include <QObject>
#include <QString>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>

class QTcpServer;
class QTcpSocket;

namespace lumora::app {
class LogBridge;
}

namespace lumora::editor {

class EditorContext;

/// Localhost MCP (Model Context Protocol, Streamable HTTP JSON-RPC 2.0) server embedded in the
/// Lumora Editor so external AI agents (Claude, Cursor, Antigravity, etc.) can inspect and edit
/// the live scene, components, scripts, play mode, and logs safely through EditorContext undo/redo.
class LUMORA_EDITOR_API McpServer final : public QObject {
    Q_OBJECT
public:
    static constexpr std::uint16_t kDefaultPort = 47890;

    struct Callbacks {
        std::function<QString()> projectName;
        std::function<std::filesystem::path()> projectRoot;
        std::function<QString()> scenePath;
        std::function<bool()> isPlaying;
        std::function<bool()> isPaused;
        std::function<bool()> inCollabSession;
        std::function<bool()> saveScene;
        std::function<void()> play;
        std::function<void()> togglePause;
        std::function<void()> stop;
        std::function<QByteArray(int width, int height)> captureViewportPng;
        std::function<bool(const std::optional<glm::vec3>& position, const std::optional<glm::vec3>& lookAt,
                           const std::optional<Uuid>& focusEntity, float distance, glm::vec3* outPos,
                           glm::vec3* outTarget)>
            setCamera;
        std::function<void(const QString& relativePath)> onMaterialWritten;
        std::function<bool(const std::string& code, std::string& error)> runPlutoConsole;
        app::LogBridge* logBridge = nullptr;
    };

    McpServer(EditorContext& ctx, Callbacks callbacks, QObject* parent = nullptr);
    ~McpServer() override;

    /// Starts listening on 127.0.0.1:<port>. Pass 0 for an OS-assigned ephemeral port.
    /// If `fallbackRange` is true and `port` is busy, tries up to 10 consecutive ports.
    bool start(std::uint16_t port = kDefaultPort, bool fallbackRange = false);
    void stop();

    [[nodiscard]] bool isRunning() const noexcept;
    [[nodiscard]] std::uint16_t port() const noexcept;
    [[nodiscard]] QString endpointUrl() const;
    [[nodiscard]] QString lastError() const noexcept { return lastError_; }
    /// Ready-to-paste MCP client configuration snippet for this server's URL.
    [[nodiscard]] QString clientConfigJson() const;

    /// Handles a single JSON-RPC 2.0 request object and returns the JSON-RPC response object
    /// (or empty json::value_t::null for notifications). Exposed for direct unit testing.
    [[nodiscard]] nlohmann::json handleJsonRpc(const nlohmann::json& request);

signals:
    void stateChanged(bool running, quint16 port);

private:
    struct ConnectionBuffer {
        QByteArray data;
    };

    void onNewConnection();
    void onReadyRead(QTcpSocket* socket);
    void processHttpRequest(QTcpSocket* socket, const QByteArray& rawHeader, const QByteArray& body);
    void sendHttpResponse(QTcpSocket* socket, int statusCode, const QByteArray& reason,
                          const QByteArray& contentType, const QByteArray& body,
                          const QByteArray& extraHeaders = {});

    [[nodiscard]] nlohmann::json toolDefinitions() const;
    [[nodiscard]] nlohmann::json callTool(const std::string& name, const nlohmann::json& args);
    [[nodiscard]] nlohmann::json resourceDefinitions() const;
    [[nodiscard]] nlohmann::json readResource(const std::string& uri);

    EditorContext& ctx_;
    Callbacks cb_;
    QTcpServer* server_ = nullptr;
    QHash<QTcpSocket*, ConnectionBuffer> buffers_;
    QString sessionId_;
    QString lastError_;
};

} // namespace lumora::editor

