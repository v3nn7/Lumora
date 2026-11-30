#include "common/DiscordPresence.hpp"

#include "core/Log.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QtEndian>

#include <algorithm>

#ifndef LUMORA_DISCORD_APPLICATION_ID
#define LUMORA_DISCORD_APPLICATION_ID ""
#endif

namespace lumora::app {

namespace discord {

namespace {
constexpr qsizetype kHeaderSize = 8;
constexpr quint32 kMaxPayload = 1u << 20;  // Discord's own frames are a few kilobytes

QString clipped(const QString& text) { return text.left(128); }  // Discord's limit per field
} // namespace

QByteArray encodeFrame(Opcode opcode, const QJsonObject& payload) {
    const QByteArray json = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    QByteArray out(kHeaderSize, '\0');
    qToLittleEndian(static_cast<quint32>(opcode), out.data());
    qToLittleEndian(static_cast<quint32>(json.size()), out.data() + 4);
    return out + json;
}

std::optional<Frame> takeFrame(QByteArray& buffer, bool* malformed) {
    if (malformed != nullptr) *malformed = false;
    if (buffer.size() < kHeaderSize) return std::nullopt;
    const auto opcode = qFromLittleEndian<quint32>(buffer.constData());
    const auto length = qFromLittleEndian<quint32>(buffer.constData() + 4);
    if (opcode > static_cast<quint32>(Opcode::Pong) || length > kMaxPayload) {
        if (malformed != nullptr) *malformed = true;
        buffer.clear();
        return std::nullopt;
    }
    if (buffer.size() < kHeaderSize + static_cast<qsizetype>(length)) return std::nullopt;
    const QJsonDocument doc = QJsonDocument::fromJson(buffer.mid(kHeaderSize, static_cast<qsizetype>(length)));
    buffer.remove(0, kHeaderSize + static_cast<qsizetype>(length));
    if (!doc.isObject()) {
        if (malformed != nullptr) *malformed = true;
        return std::nullopt;
    }
    return Frame{static_cast<Opcode>(opcode), doc.object()};
}

QJsonObject activityJson(const Activity& activity) {
    QJsonObject out{{QStringLiteral("type"), 0}};  // "Playing"
    if (!activity.details.isEmpty()) out[QStringLiteral("details")] = clipped(activity.details);
    if (!activity.state.isEmpty()) out[QStringLiteral("state")] = clipped(activity.state);
    if (activity.started.isValid()) {
        out[QStringLiteral("timestamps")] = QJsonObject{{QStringLiteral("start"), activity.started.toSecsSinceEpoch()}};
    }
    if (!activity.largeImage.isEmpty()) {
        QJsonObject assets{{QStringLiteral("large_image"), activity.largeImage}};
        if (!activity.largeText.isEmpty()) assets[QStringLiteral("large_text")] = clipped(activity.largeText);
        out[QStringLiteral("assets")] = assets;
    }
    if (!activity.buttonLabel.isEmpty() && !activity.buttonUrl.isEmpty()) {
        out[QStringLiteral("buttons")] = QJsonArray{
            QJsonObject{{QStringLiteral("label"), activity.buttonLabel.left(32)}, {QStringLiteral("url"), activity.buttonUrl}}};
    }
    return out;
}

QStringList endpointCandidates() {
    QStringList out;
#ifdef Q_OS_WIN
    // Named pipes: QLocalSocket puts \\.\pipe\ in front of a bare name.
    for (int i = 0; i < 10; ++i) out << QStringLiteral("discord-ipc-%1").arg(i);
#else
    QStringList bases;
    for (const char* variable : {"XDG_RUNTIME_DIR", "TMPDIR", "TMP", "TEMP"}) {
        const QString value = qEnvironmentVariable(variable);
        if (!value.isEmpty() && !bases.contains(value)) bases << value;
    }
    if (!bases.contains(QStringLiteral("/tmp"))) bases << QStringLiteral("/tmp");
    // Discord itself, then its Flatpak and Snap packages, which keep the socket in a subfolder.
    const QStringList folders{QString(), QStringLiteral("app/com.discordapp.Discord"), QStringLiteral("snap.discord")};
    for (int i = 0; i < 10; ++i) {
        for (const QString& base : bases) {
            for (const QString& folder : folders) {
                const QString path = QDir(QDir(base).filePath(folder)).filePath(QStringLiteral("discord-ipc-%1").arg(i));
                if (QFileInfo::exists(path)) out << path;
            }
        }
    }
#endif
    return out;
}

QString applicationId() {
    const QString fromEnvironment = qEnvironmentVariable("LUMORA_DISCORD_APPLICATION_ID").trimmed();
    return fromEnvironment.isEmpty() ? QStringLiteral(LUMORA_DISCORD_APPLICATION_ID) : fromEnvironment;
}

} // namespace discord

DiscordPresence::DiscordPresence(QString applicationId, QObject* parent)
    : QObject(parent), applicationId_(std::move(applicationId)) {
    retry_.setSingleShot(true);
    retry_.setInterval(20000);
    connect(&retry_, &QTimer::timeout, this, &DiscordPresence::connectNow);
    sendTimer_.setSingleShot(true);
    connect(&sendTimer_, &QTimer::timeout, this, &DiscordPresence::send);
}

DiscordPresence::~DiscordPresence() {
    if (ready_ && socket_ != nullptr) {
        // Leave the profile as it was before the editor started.
        write(discord::Opcode::Frame, {{QStringLiteral("cmd"), QStringLiteral("SET_ACTIVITY")},
                                       {QStringLiteral("args"), QJsonObject{{QStringLiteral("pid"), QCoreApplication::applicationPid()}}},
                                       {QStringLiteral("nonce"), QString::number(++nonce_)}});
        socket_->waitForBytesWritten(200);
    }
    if (socket_ != nullptr) socket_->disconnect(this);
}

void DiscordPresence::setIntervals(int retryMs, int sendDelayMs) {
    retry_.setInterval(retryMs);
    sendDelayMs_ = sendDelayMs;
}

void DiscordPresence::connectNow() {
    if (applicationId_.isEmpty()) return;
    if (socket_ != nullptr && socket_->state() != QLocalSocket::UnconnectedState) return;
    if (!overrideEndpoints_) endpoints_ = discord::endpointCandidates();
    endpointIndex_ = 0;
    tryNextEndpoint();
}

void DiscordPresence::setEndpoints(QStringList endpoints) {
    endpoints_ = std::move(endpoints);
    overrideEndpoints_ = true;
}

void DiscordPresence::tryNextEndpoint() {
    if (socket_ != nullptr) {
        socket_->disconnect(this);
        socket_->abort();
        socket_.release()->deleteLater();
    }
    connected_ = false;
    if (endpointIndex_ >= endpoints_.size()) {
        retry_.start();  // Discord is not running (yet)
        return;
    }
    socket_ = std::make_unique<QLocalSocket>();
    QLocalSocket* socket = socket_.get();
    connect(socket, &QLocalSocket::connected, this, &DiscordPresence::onConnected);
    connect(socket, &QLocalSocket::readyRead, this, &DiscordPresence::onReadable);
    connect(socket, &QLocalSocket::disconnected, this, &DiscordPresence::onDisconnected);
    connect(socket, &QLocalSocket::errorOccurred, this, [this, socket](QLocalSocket::LocalSocketError) {
        if (socket != socket_.get() || connected_) return;  // after connecting, `disconnected` handles it
        ++endpointIndex_;
        QTimer::singleShot(0, this, &DiscordPresence::tryNextEndpoint);  // not inside the socket's own signal
    });
    socket->connectToServer(endpoints_[endpointIndex_]);
}

void DiscordPresence::onConnected() {
    connected_ = true;
    buffer_.clear();
    write(discord::Opcode::Handshake, {{QStringLiteral("v"), 1}, {QStringLiteral("client_id"), applicationId_}});
}

void DiscordPresence::onReadable() {
    if (socket_ == nullptr) return;
    buffer_ += socket_->readAll();
    for (;;) {
        bool malformed = false;
        auto frame = discord::takeFrame(buffer_, &malformed);
        if (malformed) {
            log::warn("Discord", "unexpected data from Discord; reconnecting later");
            socket_->abort();
            return;
        }
        if (!frame) return;
        switch (frame->opcode) {
            case discord::Opcode::Ping: write(discord::Opcode::Pong, frame->payload); break;
            case discord::Opcode::Close:
                log::info("Discord", "Discord closed the connection: {}",
                          frame->payload.value(QStringLiteral("message")).toString().toStdString());
                socket_->abort();
                return;
            case discord::Opcode::Frame: {
                const QString event = frame->payload.value(QStringLiteral("evt")).toString();
                if (event == QStringLiteral("READY") && !ready_) {
                    ready_ = true;
                    log::info("Discord", "connected: Rich Presence is on");
                    emit connectedChanged(true);
                    dirty_ = true;
                    scheduleSend();
                } else if (event == QStringLiteral("ERROR")) {
                    const QJsonObject data = frame->payload.value(QStringLiteral("data")).toObject();
                    log::warn("Discord", "Discord refused an update: {}", data.value(QStringLiteral("message")).toString().toStdString());
                }
                break;
            }
            default: break;
        }
    }
}

void DiscordPresence::onDisconnected() {
    const bool was = ready_;
    ready_ = false;
    connected_ = false;
    sendTimer_.stop();
    if (was) emit connectedChanged(false);
    retry_.start();  // Discord quit or restarted: look for it again later
}

void DiscordPresence::setActivity(const discord::Activity& activity) {
    if (wanted_ && discord::activityJson(*wanted_) == discord::activityJson(activity)) return;  // nothing new
    wanted_ = activity;
    dirty_ = true;
    scheduleSend();
}

void DiscordPresence::clearActivity() {
    wanted_.reset();
    dirty_ = true;
    scheduleSend();
}

void DiscordPresence::scheduleSend() {
    if (!ready_ || !dirty_ || sendTimer_.isActive()) return;
    const qint64 since = lastSent_.isValid() ? lastSent_.msecsTo(QDateTime::currentDateTimeUtc()) : sendDelayMs_;
    sendTimer_.start(static_cast<int>(std::clamp<qint64>(sendDelayMs_ - since, 0, sendDelayMs_)));
}

void DiscordPresence::send() {
    if (!ready_ || !dirty_) return;
    QJsonObject args{{QStringLiteral("pid"), QCoreApplication::applicationPid()}};
    if (wanted_) args[QStringLiteral("activity")] = discord::activityJson(*wanted_);
    write(discord::Opcode::Frame, {{QStringLiteral("cmd"), QStringLiteral("SET_ACTIVITY")},
                                   {QStringLiteral("args"), args},
                                   {QStringLiteral("nonce"), QString::number(++nonce_)}});
    dirty_ = false;
    lastSent_ = QDateTime::currentDateTimeUtc();
}

void DiscordPresence::write(discord::Opcode opcode, const QJsonObject& payload) {
    if (socket_ == nullptr || socket_->state() != QLocalSocket::ConnectedState) return;
    socket_->write(discord::encodeFrame(opcode, payload));
    socket_->flush();
}

} // namespace lumora::app
