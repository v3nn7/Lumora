// Discord Rich Presence: what the user is doing in Lumora, shown on their Discord profile.
//
// The desktop Discord client listens on a local pipe (Windows: \\.\pipe\discord-ipc-N; elsewhere a
// socket named discord-ipc-N in the runtime or temporary folder). Messages are frames: a little-
// endian opcode and length, then JSON. After a handshake with the application's id, SET_ACTIVITY
// commands set what the profile shows. No Discord library is needed, and nothing leaves the
// machine except through the user's own Discord client. Without Discord running nothing happens;
// the connection is retried now and then, so starting Discord later still works.
#pragma once

#include "common/ModuleExport.hpp"

#include <QByteArray>
#include <QDateTime>
#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <QTimer>

#include <memory>
#include <optional>

class QLocalSocket;

namespace lumora::app {

namespace discord {

enum class Opcode : quint32 { Handshake = 0, Frame = 1, Close = 2, Ping = 3, Pong = 4 };

struct Frame {
    Opcode opcode = Opcode::Frame;
    QJsonObject payload;
};

/// One frame: opcode and payload length (little-endian 32-bit), then the compact JSON payload.
[[nodiscard]] LUMORA_APPCOMMON_API QByteArray encodeFrame(Opcode opcode, const QJsonObject& payload);
/// Takes the first whole frame off the front of `buffer`; nullopt while it is incomplete. A frame
/// that is not valid (unknown opcode, absurd length, not a JSON object) sets `malformed`.
[[nodiscard]] LUMORA_APPCOMMON_API std::optional<Frame> takeFrame(QByteArray& buffer, bool* malformed = nullptr);

/// What the editor shows.
struct Activity {
    QString details;       // first line, e.g. the project's name
    QString state;         // second line, e.g. "Editing" or "Playtesting"
    QDateTime started;     // "elapsed" counter from here; invalid = none
    QString largeImage = QStringLiteral("lumora");  // an asset uploaded to the Discord application
    QString largeText;     // tooltip of the image
    QString buttonLabel;   // one link button (empty = none)
    QString buttonUrl;
};

/// The `activity` object of SET_ACTIVITY ("Playing", the two lines, timestamps, image, buttons).
[[nodiscard]] LUMORA_APPCOMMON_API QJsonObject activityJson(const Activity& activity);
/// Where Discord's IPC endpoints may be, in the order to try (QLocalSocket server names/paths).
[[nodiscard]] LUMORA_APPCOMMON_API QStringList endpointCandidates();
/// The Discord application this build reports as: LUMORA_DISCORD_APPLICATION_ID in the
/// environment, else the id configured at build time; empty = Rich Presence is off.
[[nodiscard]] LUMORA_APPCOMMON_API QString applicationId();

} // namespace discord

/// Keeps the user's Discord activity in step with `setActivity`, connecting when Discord runs.
class LUMORA_APPCOMMON_API DiscordPresence final : public QObject {
    Q_OBJECT
public:
    explicit DiscordPresence(QString applicationId, QObject* parent = nullptr);
    ~DiscordPresence() override;

    /// Shows `activity` (sent at most every few seconds: Discord rate-limits updates).
    void setActivity(const discord::Activity& activity);
    /// Removes the activity from the profile.
    void clearActivity();

    [[nodiscard]] bool isConnected() const noexcept { return ready_; }
    /// Tests: endpoints to try instead of Discord's real ones; how often to retry and to send.
    void setEndpoints(QStringList endpoints);
    void setIntervals(int retryMs, int sendDelayMs);
    /// Starts looking for Discord (and keeps looking now and then until it is found).
    void connectNow();

signals:
    void connectedChanged(bool connected);

private:
    void tryNextEndpoint();
    void onConnected();
    void onReadable();
    void onDisconnected();
    void scheduleSend();
    void send();
    void write(discord::Opcode opcode, const QJsonObject& payload);

    QString applicationId_;
    QStringList endpoints_;
    bool overrideEndpoints_ = false;
    int endpointIndex_ = 0;
    std::unique_ptr<QLocalSocket> socket_;
    QByteArray buffer_;
    bool connected_ = false;  // the socket is connected (the handshake may still be running)
    bool ready_ = false;      // Discord answered the handshake
    std::optional<discord::Activity> wanted_;  // nullopt = clear
    bool dirty_ = false;
    QTimer retry_;
    QTimer sendTimer_;
    QDateTime lastSent_;
    int sendDelayMs_ = 4000;
    quint64 nonce_ = 0;
};

} // namespace lumora::app
