// Discord Rich Presence: the IPC frame format and the conversation with a stand-in Discord client
// (a local server on a pipe/socket of its own), so no Discord is needed.
#include "common/DiscordPresence.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QLocalServer>
#include <QLocalSocket>
#include <QThread>

#include <gtest/gtest.h>

#include <functional>
#include <optional>

using namespace lumora::app;
namespace d = lumora::app::discord;

namespace {

bool waitFor(const std::function<bool()>& done, int timeoutMs = 5000) {
    QElapsedTimer timer;
    timer.start();
    while (!done()) {
        if (timer.elapsed() > timeoutMs) return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(1);
    }
    return true;
}

/// The Discord side of one connection: reads whole frames as they arrive.
struct FakeDiscord {
    QLocalSocket* peer = nullptr;
    QByteArray buffer;

    std::optional<d::Frame> next(int timeoutMs = 5000) {
        std::optional<d::Frame> frame;
        waitFor([&] {
            buffer += peer->readAll();
            frame = d::takeFrame(buffer);
            return frame.has_value();
        }, timeoutMs);
        return frame;
    }
    void send(d::Opcode opcode, const QJsonObject& payload) {
        peer->write(d::encodeFrame(opcode, payload));
        peer->flush();
    }
};

QLocalSocket* accept(QLocalServer& server) {
    waitFor([&] { return server.hasPendingConnections(); });
    return server.nextPendingConnection();
}

} // namespace

TEST(DiscordPresence, FramesRoundTripAndWaitForTheirWholePayload) {
    const QJsonObject payload{{QStringLiteral("v"), 1}, {QStringLiteral("client_id"), QStringLiteral("42")}};
    const QByteArray frame = d::encodeFrame(d::Opcode::Handshake, payload);
    ASSERT_GE(frame.size(), 8);
    EXPECT_EQ(static_cast<quint8>(frame[0]), 0u) << "opcode, little-endian";
    EXPECT_EQ(static_cast<qsizetype>(static_cast<quint8>(frame[4])), frame.size() - 8) << "payload length, little-endian";

    QByteArray buffer = frame.left(5);
    EXPECT_FALSE(d::takeFrame(buffer).has_value()) << "header not complete";
    buffer = frame.left(frame.size() - 1);
    EXPECT_FALSE(d::takeFrame(buffer).has_value()) << "payload not complete";
    buffer = frame + d::encodeFrame(d::Opcode::Ping, {{QStringLiteral("n"), 7}});
    auto first = d::takeFrame(buffer);
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(first->opcode, d::Opcode::Handshake);
    EXPECT_EQ(first->payload, payload);
    auto second = d::takeFrame(buffer);
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second->opcode, d::Opcode::Ping);
    EXPECT_TRUE(buffer.isEmpty());

    QByteArray garbage = QByteArray::fromHex("09000000020000007b7d");  // opcode 9
    bool malformed = false;
    EXPECT_FALSE(d::takeFrame(garbage, &malformed).has_value());
    EXPECT_TRUE(malformed);
}

TEST(DiscordPresence, ActivityHasTheLinesTimeImageAndButton) {
    d::Activity a;
    a.details = QStringLiteral("Own Game");
    a.state = QStringLiteral("Editing");
    a.started = QDateTime::fromSecsSinceEpoch(1'700'000'000);
    a.largeText = QStringLiteral("Lumora Engine 0.1.0");
    a.buttonLabel = QStringLiteral("Visit website");
    a.buttonUrl = QStringLiteral("https://lumoraengine.xyz");
    const QJsonObject json = d::activityJson(a);
    EXPECT_EQ(json.value(QStringLiteral("type")).toInt(), 0) << "Playing";
    EXPECT_EQ(json.value(QStringLiteral("details")).toString(), QStringLiteral("Own Game"));
    EXPECT_EQ(json.value(QStringLiteral("state")).toString(), QStringLiteral("Editing"));
    EXPECT_EQ(json.value(QStringLiteral("timestamps")).toObject().value(QStringLiteral("start")).toInteger(), 1'700'000'000);
    EXPECT_EQ(json.value(QStringLiteral("assets")).toObject().value(QStringLiteral("large_image")).toString(), QStringLiteral("lumora"));
    const QJsonArray buttons = json.value(QStringLiteral("buttons")).toArray();
    ASSERT_EQ(buttons.size(), 1);
    EXPECT_EQ(buttons[0].toObject().value(QStringLiteral("url")).toString(), QStringLiteral("https://lumoraengine.xyz"));

    d::Activity bare;
    bare.details = QString(300, QLatin1Char('x'));
    bare.largeImage.clear();
    const QJsonObject minimal = d::activityJson(bare);
    EXPECT_EQ(minimal.value(QStringLiteral("details")).toString().size(), 128) << "Discord's limit";
    EXPECT_FALSE(minimal.contains(QStringLiteral("state")));
    EXPECT_FALSE(minimal.contains(QStringLiteral("timestamps")));
    EXPECT_FALSE(minimal.contains(QStringLiteral("assets")));
    EXPECT_FALSE(minimal.contains(QStringLiteral("buttons")));
}

TEST(DiscordPresence, TalksToDiscordAndReconnectsWhenItRestarts) {
    const QString name = QStringLiteral("lumora-test-discord-%1").arg(QCoreApplication::applicationPid());
    QLocalServer::removeServer(name);
    QLocalServer server;
    ASSERT_TRUE(server.listen(name)) << server.errorString().toStdString();

    DiscordPresence presence(QStringLiteral("123456789012345678"));
    presence.setEndpoints({QStringLiteral("lumora-test-no-discord-here"), server.fullServerName()});  // the first is not there
    presence.setIntervals(50, 0);
    d::Activity activity;
    activity.details = QStringLiteral("Demo");
    activity.state = QStringLiteral("Editing");
    presence.setActivity(activity);  // before Discord answers: sent once it does
    presence.connectNow();

    FakeDiscord discord;
    discord.peer = accept(server);
    ASSERT_NE(discord.peer, nullptr);
    auto hello = discord.next();
    ASSERT_TRUE(hello.has_value());
    EXPECT_EQ(hello->opcode, d::Opcode::Handshake);
    EXPECT_EQ(hello->payload.value(QStringLiteral("client_id")).toString(), QStringLiteral("123456789012345678"));
    EXPECT_FALSE(presence.isConnected()) << "not before Discord is ready";

    discord.send(d::Opcode::Frame, {{QStringLiteral("cmd"), QStringLiteral("DISPATCH")}, {QStringLiteral("evt"), QStringLiteral("READY")}});
    auto set = discord.next();
    ASSERT_TRUE(set.has_value());
    EXPECT_TRUE(presence.isConnected());
    EXPECT_EQ(set->payload.value(QStringLiteral("cmd")).toString(), QStringLiteral("SET_ACTIVITY"));
    const QJsonObject args = set->payload.value(QStringLiteral("args")).toObject();
    EXPECT_EQ(args.value(QStringLiteral("pid")).toInteger(), QCoreApplication::applicationPid());
    EXPECT_EQ(args.value(QStringLiteral("activity")).toObject().value(QStringLiteral("details")).toString(), QStringLiteral("Demo"));
    EXPECT_FALSE(set->payload.value(QStringLiteral("nonce")).toString().isEmpty());

    discord.send(d::Opcode::Ping, {{QStringLiteral("x"), 1}});
    auto pong = discord.next();
    ASSERT_TRUE(pong.has_value());
    EXPECT_EQ(pong->opcode, d::Opcode::Pong);
    EXPECT_EQ(pong->payload.value(QStringLiteral("x")).toInt(), 1);

    presence.setActivity(activity);  // the same again: Discord rate-limits, so nothing is sent
    EXPECT_FALSE(discord.next(300).has_value());

    presence.clearActivity();
    auto cleared = discord.next();
    ASSERT_TRUE(cleared.has_value());
    EXPECT_FALSE(cleared->payload.value(QStringLiteral("args")).toObject().contains(QStringLiteral("activity")));

    // Discord quits and starts again: the editor finds it and shows the activity again.
    presence.setActivity(activity);
    (void)discord.next(300);
    discord.peer->disconnectFromServer();
    ASSERT_TRUE(waitFor([&] { return !presence.isConnected(); }));
    FakeDiscord restarted;
    restarted.peer = accept(server);
    ASSERT_NE(restarted.peer, nullptr) << "reconnects after a while";
    auto again = restarted.next();
    ASSERT_TRUE(again.has_value());
    EXPECT_EQ(again->opcode, d::Opcode::Handshake);
    restarted.send(d::Opcode::Frame, {{QStringLiteral("evt"), QStringLiteral("READY")}});
    auto resent = restarted.next();
    ASSERT_TRUE(resent.has_value());
    EXPECT_EQ(resent->payload.value(QStringLiteral("args")).toObject().value(QStringLiteral("activity")).toObject()
                  .value(QStringLiteral("details")).toString(),
              QStringLiteral("Demo"));
}

TEST(DiscordPresence, WithoutAnApplicationIdNothingConnects) {
    const QString name = QStringLiteral("lumora-test-discord-off-%1").arg(QCoreApplication::applicationPid());
    QLocalServer::removeServer(name);
    QLocalServer server;
    ASSERT_TRUE(server.listen(name));
    DiscordPresence presence{QString()};
    presence.setEndpoints({server.fullServerName()});
    presence.connectNow();
    EXPECT_FALSE(waitFor([&] { return server.hasPendingConnections(); }, 300));
}
