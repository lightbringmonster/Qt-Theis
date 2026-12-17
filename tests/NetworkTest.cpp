#include "OnlineSession.h"
#include <QElapsedTimer>
#include <QFile>
#include <QHostAddress>
#include <QProcess>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QtTest>

// 在同一进程里用回环地址连接主机与访客，验证房间号、握手和锁步输入同步。
class NetworkTest : public QObject {
    Q_OBJECT
private slots:
    void lanLockstep()
    {
        OnlineSession host;
        OnlineSession guest;
        OnlineConfig requested;
        requested.allyDurability = 3;
        requested.allyRespawnSeconds = 5;
        QString roomCode;
        bool hostMatched = false, guestMatched = false;
        bool hostDesync = false, guestDesync = false;
        quint64 hostDesyncTick = 0, guestDesyncTick = 0;
        OnlineConfig hostConfig, guestConfig;
        QStringList errors;
        QTemporaryDir hostDir, guestDir;
        QVERIFY(hostDir.isValid() && guestDir.isValid());
        host.setDataDirectory(hostDir.path());
        guest.setDataDirectory(guestDir.path());
        connect(&host, &OnlineSession::roomCreated, &host,
                [&](const QString &code) { roomCode = code; });
        connect(&host, &OnlineSession::matched, &host,
                [&](const OnlineConfig &config, bool) { hostConfig = config; hostMatched = true; });
        connect(&guest, &OnlineSession::matched, &guest,
                [&](const OnlineConfig &config, bool) { guestConfig = config; guestMatched = true; });
        connect(&host, &OnlineSession::desync, &host, [&](quint64 tick) {
            hostDesync = true;
            hostDesyncTick = tick;
        });
        connect(&guest, &OnlineSession::desync, &guest, [&](quint64 tick) {
            guestDesync = true;
            guestDesyncTick = tick;
        });
        connect(&host, &OnlineSession::error, &host,
                [&](const QString &message) { errors << "host: " + message; });
        connect(&guest, &OnlineSession::error, &guest,
                [&](const QString &message) { errors << "guest: " + message; });

        QVERIFY(host.hostLan(0, requested));
        QCOMPARE(roomCode.size(), 6);
        const quint16 port = host.listeningPort();
        QVERIFY(port != 0);
        QVERIFY(guest.joinLan(QStringLiteral("127.0.0.1"), port, roomCode));
        QTRY_VERIFY_WITH_TIMEOUT(guestMatched, 3000);
        QVERIFY(!hostMatched);
        guest.begin();
        QTRY_VERIFY_WITH_TIMEOUT(hostMatched, 3000);
        host.begin();
        QCOMPARE(hostConfig.allyDurability, 3);
        QCOMPARE(hostConfig.allyRespawnSeconds, 5);
        QCOMPARE(guestConfig.allyDurability, 3);
        QCOMPARE(guestConfig.allyRespawnSeconds, 5);
        QVERIFY(hostConfig.inputDelay > 0);
        QCOMPARE(hostConfig.inputDelay, guestConfig.inputDelay);

        GameEngine hostEngine, guestEngine;
        for (GameEngine *engine : {&hostEngine, &guestEngine}) {
            engine->mode = GameMode::DuoOnline;
            engine->allySettings.durability = hostConfig.allyDurability;
            engine->allySettings.respawnFrames = hostConfig.allyRespawnSeconds * GameEngine::Fps;
            engine->reset();
        }
        Input hostLocal;
        hostLocal.left = true;
        hostLocal.up = true;
        Input guestLocal;
        guestLocal.right = true;
        guestLocal.slow = true;
        int hostSteps = 0, guestSteps = 0;
        QElapsedTimer timer;
        timer.start();
        while ((hostSteps < 40 || guestSteps < 40) && timer.elapsed() < 5000 && errors.isEmpty()) {
            QTest::qWait(1);
            Input player, ally;
            quint64 tick = 0;
            if (hostSteps < 40 && host.tryStep(hostLocal, &player, &ally, &tick)) {
                QCOMPARE(tick, quint64(hostSteps));
                hostEngine.step(player, ally);
                ++hostSteps;
            }
            if (guestSteps < 40 && guest.tryStep(guestLocal, &player, &ally, &tick)) {
                QCOMPARE(tick, quint64(guestSteps));
                guestEngine.step(player, ally);
                ++guestSteps;
            }
        }
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(hostSteps, 40);
        QCOMPARE(guestSteps, 40);
        QCOMPARE(hostEngine.frame, 40);
        QCOMPARE(guestEngine.frame, 40);
        QCOMPARE(hostEngine.stateChecksum(), guestEngine.stateChecksum());
        QVERIFY(hostEngine.player.x() < 270.f);
        QVERIFY(guestEngine.player.x() < 270.f);
        QVERIFY(hostEngine.ally.pos.x() > 214.f);
        QVERIFY(guestEngine.ally.pos.x() > 214.f);
        host.sendChecksum(123, 0xAAAAULL);
        guest.sendChecksum(123, 0xBBBBULL);
        QTRY_VERIFY_WITH_TIMEOUT(hostDesync && guestDesync, 3000);
        // 不同步提示带帧号；两端各留一行 desync.log，校验值互相吻合。
        QCOMPARE(hostDesyncTick, quint64(123));
        QCOMPARE(guestDesyncTick, quint64(123));
        QFile hostLog(hostDir.path() + QStringLiteral("/desync.log"));
        QFile guestLog(guestDir.path() + QStringLiteral("/desync.log"));
        QVERIFY(hostLog.open(QIODevice::ReadOnly | QIODevice::Text));
        QVERIFY(guestLog.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString hostLine = QString::fromUtf8(hostLog.readAll());
        const QString guestLine = QString::fromUtf8(guestLog.readAll());
        QVERIFY(hostLine.contains(QStringLiteral("tick=123")));
        QVERIFY(hostLine.contains(QStringLiteral("local=aaaa")));
        QVERIFY(hostLine.contains(QStringLiteral("remote=bbbb")));
        QVERIFY(guestLine.contains(QStringLiteral("tick=123")));
        QVERIFY(guestLine.contains(QStringLiteral("local=bbbb")));
        QVERIFY(guestLine.contains(QStringLiteral("remote=aaaa")));
        QCOMPARE(hostLine.count(QLatin1Char('\n')), 1);
        QCOMPARE(guestLine.count(QLatin1Char('\n')), 1);
        host.abort();
        guest.abort();
    }

    void handshakeWrongCode()
    {
        OnlineSession host;
        OnlineConfig requested;
        QString roomCode;
        bool hostMatched = false;
        QStringList hostErrors;
        connect(&host, &OnlineSession::roomCreated, &host,
                [&](const QString &code) { roomCode = code; });
        connect(&host, &OnlineSession::matched, &host,
                [&](const OnlineConfig &, bool) { hostMatched = true; });
        connect(&host, &OnlineSession::error, &host,
                [&](const QString &message) { hostErrors << message; });
        QVERIFY(host.hostLan(0, requested));
        const quint16 port = host.listeningPort();

        // 错误房间号的连接被拒绝并收到提示，房主保持监听。
        OnlineSession guest;
        bool matched = false;
        QStringList guestErrors;
        connect(&guest, &OnlineSession::matched, &guest,
                [&](const OnlineConfig &, bool) { matched = true; });
        connect(&guest, &OnlineSession::error, &guest,
                [&](const QString &message) { guestErrors << message; });
        QVERIFY(guest.joinLan(QStringLiteral("127.0.0.1"), port, QStringLiteral("000000")));
        QTRY_VERIFY_WITH_TIMEOUT(!guestErrors.isEmpty(), 3000);
        QVERIFY(!matched);
        QVERIFY(guestErrors.first().contains(QStringLiteral("房间号")));
        QVERIFY(hostErrors.isEmpty());
        QVERIFY(host.isActive());

        // 被拒绝后用正确房间号仍能加入同一房间。
        QVERIFY(guest.joinLan(QStringLiteral("127.0.0.1"), port, roomCode));
        QTRY_VERIFY_WITH_TIMEOUT(matched, 3000);
        QVERIFY(!hostMatched);
        QVERIFY(hostErrors.isEmpty());
        guest.abort();
        host.abort();
    }

    void handshakeSilentTimeout()
    {
        OnlineSession host;
        OnlineConfig requested;
        QString roomCode;
        connect(&host, &OnlineSession::roomCreated, &host,
                [&](const QString &code) { roomCode = code; });
        QVERIFY(host.hostLan(0, requested));
        const quint16 port = host.listeningPort();

        // 不发送 hello 的连接在 5 秒后被断开，房间仍然可用。
        QTcpSocket silent;
        silent.connectToHost(QHostAddress::LocalHost, port);
        QTRY_VERIFY_WITH_TIMEOUT(silent.state() == QAbstractSocket::ConnectedState, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(silent.state() == QAbstractSocket::UnconnectedState, 9000);

        OnlineSession guest;
        bool matched = false;
        connect(&guest, &OnlineSession::matched, &guest,
                [&](const OnlineConfig &, bool) { matched = true; });
        QVERIFY(guest.joinLan(QStringLiteral("127.0.0.1"), port, roomCode));
        QTRY_VERIFY_WITH_TIMEOUT(matched, 3000);
        guest.abort();
        host.abort();
    }

    void handshakeBuildMismatch()
    {
        QVERIFY2(OnlineSession::buildIdentity().startsWith(QStringLiteral("2/")),
                 qPrintable(QStringLiteral("unexpected build identity: %1")
                                .arg(OnlineSession::buildIdentity())));
        OnlineSession host;
        OnlineConfig requested;
        QString roomCode;
        QStringList hostErrors;
        bool hostMatched = false;
        connect(&host, &OnlineSession::roomCreated, &host,
                [&](const QString &code) { roomCode = code; });
        connect(&host, &OnlineSession::matched, &host,
                [&](const OnlineConfig &, bool) { hostMatched = true; });
        connect(&host, &OnlineSession::error, &host,
                [&](const QString &message) { hostErrors << message; });
        QVERIFY(host.hostLan(0, requested));
        const quint16 port = host.listeningPort();

        // 改写本端构建标识后，配对被拒绝，房主保持监听。
        OnlineSession guest;
        bool matched = false;
        QStringList guestErrors;
        connect(&guest, &OnlineSession::matched, &guest,
                [&](const OnlineConfig &, bool) { matched = true; });
        connect(&guest, &OnlineSession::error, &guest,
                [&](const QString &message) { guestErrors << message; });
        guest.setTestBuild(QStringLiteral("9/0000000/test-badarch"));
        QVERIFY(guest.joinLan(QStringLiteral("127.0.0.1"), port, roomCode));
        QTRY_VERIFY_WITH_TIMEOUT(!guestErrors.isEmpty(), 3000);
        QVERIFY(!matched);
        QVERIFY(guestErrors.first().contains(QStringLiteral("版本不一致")));
        QVERIFY(hostErrors.isEmpty());

        OnlineSession normalGuest;
        bool normalMatched = false;
        connect(&normalGuest, &OnlineSession::matched, &normalGuest,
                [&](const OnlineConfig &, bool) { normalMatched = true; });
        QVERIFY(normalGuest.joinLan(QStringLiteral("127.0.0.1"), port, roomCode));
        QTRY_VERIFY_WITH_TIMEOUT(normalMatched, 3000);
        QVERIFY(!hostMatched);
        QVERIFY(hostErrors.isEmpty());
        normalGuest.abort();
        guest.abort();
        host.abort();
    }

    void heartbeatRtt()
    {
        OnlineSession host, guest;
        OnlineConfig requested;
        QString roomCode;
        bool guestMatched = false, hostMatched = false;
        QStringList errors;
        connect(&host, &OnlineSession::roomCreated, &host,
                [&](const QString &code) { roomCode = code; });
        connect(&host, &OnlineSession::matched, &host,
                [&](const OnlineConfig &, bool) { hostMatched = true; });
        connect(&guest, &OnlineSession::matched, &guest,
                [&](const OnlineConfig &, bool) { guestMatched = true; });
        connect(&host, &OnlineSession::error, &host,
                [&](const QString &message) { errors << "host: " + message; });
        connect(&guest, &OnlineSession::error, &guest,
                [&](const QString &message) { errors << "guest: " + message; });
        QVERIFY(host.hostLan(0, requested));
        QVERIFY(guest.joinLan(QStringLiteral("127.0.0.1"), host.listeningPort(), roomCode));
        QTRY_VERIFY_WITH_TIMEOUT(guestMatched, 3000);
        QVERIFY(!hostMatched);
        guest.begin();
        QTRY_VERIFY_WITH_TIMEOUT(hostMatched, 3000);
        host.begin();

        // 心跳让两端在一秒内交换 ping/pong，得到往返时延样本；测试事件循环有调度粒度，只设宽松上限。
        QTRY_VERIFY_WITH_TIMEOUT(host.rttMsec() >= 0 && guest.rttMsec() >= 0, 3000);
        QVERIFY(host.rttMsec() <= 60);
        QVERIFY(guest.rttMsec() <= 60);

        host.abort();
        guest.abort();
        QTest::qWait(100);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
    }

    void silentDisconnect()
    {
        OnlineSession host, guest;
        OnlineConfig requested;
        QString roomCode;
        QStringList errors;
        connect(&host, &OnlineSession::roomCreated, &host,
                [&](const QString &code) { roomCode = code; });
        connect(&host, &OnlineSession::error, &host,
                [&](const QString &message) { errors << "host: " + message; });
        connect(&guest, &OnlineSession::error, &guest,
                [&](const QString &message) { errors << "guest: " + message; });
        QVERIFY(host.hostLan(0, requested));
        QVERIFY(guest.joinLan(QStringLiteral("127.0.0.1"), host.listeningPort(), roomCode));
        bool guestMatched = false, hostMatched = false;
        connect(&guest, &OnlineSession::matched, &guest,
                [&](const OnlineConfig &, bool) { guestMatched = true; });
        connect(&host, &OnlineSession::matched, &host,
                [&](const OnlineConfig &, bool) { hostMatched = true; });
        QTRY_VERIFY_WITH_TIMEOUT(guestMatched, 3000);
        guest.begin();
        QTRY_VERIFY_WITH_TIMEOUT(hostMatched, 3000);
        host.begin();
        QTest::qWait(50);

        // 静默超时缩短到测试量级：对端不再发来任何消息时快速给出“对方连接中断”。
        host.setTestSilentTimeout(700);
        guest.setTestSilentTimeout(400);
        host.setTestMute(true);
        guest.setTestMute(true);
        QTRY_VERIFY_WITH_TIMEOUT(errors.count() >= 2, 5000);
        QVERIFY(errors.join(QStringLiteral("; ")).contains(QStringLiteral("对方连接中断")));
        host.abort();
        guest.abort();
    }

    void byeOnAbort()
    {
        OnlineSession host, guest;
        OnlineConfig requested;
        QString roomCode;
        bool guestPeerLeft = false, hostPeerLeft = false;
        connect(&host, &OnlineSession::roomCreated, &host,
                [&](const QString &code) { roomCode = code; });
        connect(&guest, &OnlineSession::peerLeft, &guest, [&] { guestPeerLeft = true; });
        connect(&host, &OnlineSession::peerLeft, &host, [&] { hostPeerLeft = true; });
        QVERIFY(host.hostLan(0, requested));
        QVERIFY(guest.joinLan(QStringLiteral("127.0.0.1"), host.listeningPort(), roomCode));
        bool guestMatched = false, hostMatched = false;
        connect(&guest, &OnlineSession::matched, &guest,
                [&](const OnlineConfig &, bool) { guestMatched = true; });
        connect(&host, &OnlineSession::matched, &host,
                [&](const OnlineConfig &, bool) { hostMatched = true; });
        QTRY_VERIFY_WITH_TIMEOUT(guestMatched, 3000);
        guest.begin();
        QTRY_VERIFY_WITH_TIMEOUT(hostMatched, 3000);
        host.begin();
        QTest::qWait(50);

        // 对局中主动退出先发 bye：对端立即得到退出提示，而不是等静默超时。
        host.abort();
        QTRY_VERIFY_WITH_TIMEOUT(guestPeerLeft, 2000);
        QVERIFY(!hostPeerLeft);
        guest.abort();
    }

    void lanDiscovery()
    {
        // 测试使用独立的发现/宣告端口，避免与真实端口或其他会话冲突。
        OnlineSession host, guest;
        OnlineConfig requested;
        QString roomCode;
        QStringList errors;
        bool guestMatched = false, hostMatched = false;
        connect(&host, &OnlineSession::roomCreated, &host,
                [&](const QString &code) { roomCode = code; });
        connect(&guest, &OnlineSession::matched, &guest,
                [&](const OnlineConfig &, bool) { guestMatched = true; });
        connect(&host, &OnlineSession::matched, &host,
                [&](const OnlineConfig &, bool) { hostMatched = true; });
        connect(&guest, &OnlineSession::error, &guest,
                [&](const QString &message) { errors << "guest: " + message; });
        connect(&host, &OnlineSession::error, &host,
                [&](const QString &message) { errors << "host: " + message; });

        QVERIFY(host.hostLan(0, requested, QStringLiteral("房主A"), 19011, 19012));
        const quint16 tcpPort = host.listeningPort();
        QVERIFY(tcpPort != 0);

        // 加入方在发现端口上收到宣告：昵称、房间号与 TCP 端口都来自宣告。
        bool found = false;
        QString foundName, foundCode;
        quint16 foundPort = 0;
        connect(&guest, &OnlineSession::roomFound, &guest,
                [&](const QString &, const QString &, quint16 port, const QString &name,
                    const QString &code) {
            found = true;
            foundName = name;
            foundCode = code;
            foundPort = port;
        });
        guest.startDiscovery(19012);
        QTRY_VERIFY_WITH_TIMEOUT(found, 3000);
        QCOMPARE(foundName, QStringLiteral("房主A"));
        QCOMPARE(foundCode, roomCode);
        QCOMPARE(foundPort, tcpPort);
        QVERIFY(!guest.isActive());

        // 手输 IP 加入：探测得到宣告后按其中的端口与房间号连接。
        QVERIFY(guest.joinLanByProbe(QStringLiteral("127.0.0.1"), 19011, 3000));
        QTRY_VERIFY_WITH_TIMEOUT(guestMatched, 3000);
        QCOMPARE(guest.roomCode(), roomCode);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        guest.begin();
        QTRY_VERIFY_WITH_TIMEOUT(hostMatched, 3000);
        host.begin();

        // 房间结束后不再宣告。
        host.abort();
        guest.abort();
        OnlineSession watcher;
        bool seen = false;
        connect(&watcher, &OnlineSession::roomFound, &watcher,
                [&](const QString &, const QString &, quint16, const QString &, const QString &) {
            seen = true;
        });
        watcher.startDiscovery(19012);
        QTest::qWait(2500);
        QVERIFY(!seen);
        watcher.stopDiscovery();
    }

    void lanProbeTimeout()
    {
        // 没有房主回应时 3 秒内给出明确提示，不会一直停在“正在连接”。
        OnlineSession guest;
        QStringList errors;
        connect(&guest, &OnlineSession::error, &guest,
                [&](const QString &message) { errors << message; });
        QVERIFY(guest.joinLanByProbe(QStringLiteral("127.0.0.1"), 19099, 1500));
        QTRY_VERIFY_WITH_TIMEOUT(!errors.isEmpty(), 3000);
        QVERIFY(errors.first().contains(QStringLiteral("未发现房间")));
        QVERIFY(!guest.isActive());
    }

    // 用合成余量报告直接验证延迟调整规则（不依赖真实网络节奏）。
    void adaptiveDelayRules()
    {
        OnlineSession host, guest;
        OnlineConfig requested;
        QString roomCode;
        QStringList errors;
        connect(&host, &OnlineSession::roomCreated, &host,
                [&](const QString &code) { roomCode = code; });
        connect(&host, &OnlineSession::error, &host,
                [&](const QString &message) { errors << "host: " + message; });
        connect(&guest, &OnlineSession::error, &guest,
                [&](const QString &message) { errors << "guest: " + message; });
        QVERIFY(host.hostLan(0, requested));
        QVERIFY(guest.joinLan(QStringLiteral("127.0.0.1"), host.listeningPort(), roomCode));
        bool guestMatched = false, hostMatched = false;
        connect(&guest, &OnlineSession::matched, &guest,
                [&](const OnlineConfig &, bool) { guestMatched = true; });
        connect(&host, &OnlineSession::matched, &host,
                [&](const OnlineConfig &, bool) { hostMatched = true; });
        QTRY_VERIFY_WITH_TIMEOUT(guestMatched, 3000);
        guest.begin();
        QTRY_VERIFY_WITH_TIMEOUT(hostMatched, 3000);
        host.begin();
        QCOMPARE(host.inputDelayFrames(), 2);
        QCOMPARE(guest.inputDelayFrames(), 2);

        const Input inA{true, false, true, false, false, false};
        const Input inB{false, true, false, false, true, false};
        auto pump = [&inA, &inB](OnlineSession &a, OnlineSession &b, int pairs) {
            for (int i = 0; i < pairs; ++i) {
                Input p, al;
                quint64 t = 0;
                if (!a.tryStep(inA, &p, &al, &t))
                    QTest::qWait(2);
                b.tryStep(inB, &p, &al, &t);
            }
        };
        // 余量充足时不上升（目标被钳在 2 帧）。
        host.sendTestSlack(5);
        pump(host, guest, 4);
        QCOMPARE(host.inputDelayFrames(), 2);
        // 余量只有 1 帧时向上爬 1 帧。
        host.sendTestSlack(1);
        pump(host, guest, 4);
        QCOMPARE(host.inputDelayFrames(), 3);
        // 余量为 0（发生过等待）时直接跳到“延迟 + 3”。
        host.sendTestSlack(0);
        pump(host, guest, 4);
        QCOMPARE(host.inputDelayFrames(), 6);
        host.sendTestSlack(0);
        pump(host, guest, 4);
        QCOMPARE(host.inputDelayFrames(), 9);
        host.sendTestSlack(0);
        pump(host, guest, 4);
        QCOMPARE(host.inputDelayFrames(), 10);
        // 最小余量充足时直接下调到位。
        host.sendTestSlack(3);
        pump(host, guest, 4);
        QCOMPARE(host.inputDelayFrames(), 9);
        host.sendTestSlack(9);
        pump(host, guest, 4);
        QCOMPARE(host.inputDelayFrames(), 2);
        // 加入方的延迟不受对端余量报告影响。
        QCOMPARE(guest.inputDelayFrames(), 2);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        host.abort();
        guest.abort();
    }

    // 用测试钩子模拟单向 100ms 发送延迟，验证真实余量报告驱动的自适应行为。
    void adaptiveDelayLatency()
    {
        OnlineSession host, guest;
        OnlineConfig requested;
        QString roomCode;
        QStringList errors;
        bool hostDesync = false, guestDesync = false;
        connect(&host, &OnlineSession::roomCreated, &host,
                [&](const QString &code) { roomCode = code; });
        connect(&host, &OnlineSession::error, &host,
                [&](const QString &message) { errors << "host: " + message; });
        connect(&guest, &OnlineSession::error, &guest,
                [&](const QString &message) { errors << "guest: " + message; });
        connect(&host, &OnlineSession::desync, &host, [&](quint64) { hostDesync = true; });
        connect(&guest, &OnlineSession::desync, &guest, [&](quint64) { guestDesync = true; });
        QVERIFY(host.hostLan(0, requested));
        QVERIFY(guest.joinLan(QStringLiteral("127.0.0.1"), host.listeningPort(), roomCode));
        bool guestMatched = false, hostMatched = false;
        connect(&guest, &OnlineSession::matched, &guest,
                [&](const OnlineConfig &, bool) { guestMatched = true; });
        connect(&host, &OnlineSession::matched, &host,
                [&](const OnlineConfig &, bool) { hostMatched = true; });
        QTRY_VERIFY_WITH_TIMEOUT(guestMatched, 3000);
        // 报告间隔要在 begin() 之前设置：begin 会按它启动报告定时器。
        guest.setTestSlackInterval(300);
        guest.begin();
        QTRY_VERIFY_WITH_TIMEOUT(hostMatched, 3000);
        host.begin();
        QCOMPARE(host.inputDelayFrames(), 2);

        GameEngine hostEngine, guestEngine;
        for (GameEngine *engine : {&hostEngine, &guestEngine}) {
            engine->mode = GameMode::DuoOnline;
            engine->allySettings.durability = 3;
            engine->allySettings.respawnFrames = 5 * GameEngine::Fps;
            engine->reset();
        }
        const Input hostLocal{true, false, true, false, false, false};
        const Input guestLocal{false, true, false, false, true, false};
        // 定时器按 60 帧节奏放行逻辑步，模拟真实对局的推进间隔。
        QTimer pump;
        pump.setTimerType(Qt::PreciseTimer);
        QElapsedTimer stepClock;
        double nextDue = 1000.0 / GameEngine::Fps;
        qint64 hostSteps = 0, guestSteps = 0, guestWaits = 0, hostDelayMax = 2;
        bool tickMismatch = false;
        QObject::connect(&pump, &QTimer::timeout, [&] {
            if (stepClock.elapsed() < nextDue)
                return;
            // 节奏固定：等待对端输入时也按名义间隔尝试，模拟真实预算循环，不因等待重锚定。
            nextDue += 1000.0 / GameEngine::Fps;
            Input p, al;
            quint64 t = 0;
            if (host.tryStep(hostLocal, &p, &al, &t)) {
                if (t != quint64(hostSteps))
                    tickMismatch = true;
                ++hostSteps;
                hostEngine.step(p, al);
                host.sendChecksum(t, hostEngine.stateChecksum());
            }
            if (guest.tryStep(guestLocal, &p, &al, &t)) {
                if (t != quint64(guestSteps))
                    tickMismatch = true;
                ++guestSteps;
                guestEngine.step(p, al);
                guest.sendChecksum(t, guestEngine.stateChecksum());
            } else {
                ++guestWaits;
            }
            hostDelayMax = qMax<qint64>(hostDelayMax, host.inputDelayFrames());
        });
        stepClock.start();
        pump.start(4);

        // 健康回环：初始 2 帧不应明显上升（事件循环分发量化最多让均衡点多 1–2 帧）。
        QTest::qWait(2000);
        const int healthyDelay = host.inputDelayFrames();
        QVERIFY2(healthyDelay >= 2 && healthyDelay <= 4,
                 qPrintable(QStringLiteral("healthy delay out of range: %1").arg(healthyDelay)));

        // 人为让 host→guest 的发送延迟 100 ms：对端报告余量后，发送端延迟升到 9 帧左右。
        host.setTestSendDelay(100);
        QTest::qWait(6000);
        QVERIFY2(hostDelayMax >= 7,
                 qPrintable(QStringLiteral("delay did not rise: max %1 now %2")
                                .arg(hostDelayMax).arg(host.inputDelayFrames())));
        QVERIFY(hostDelayMax <= 10);
        QVERIFY(host.inputDelayFrames() >= 5);
        QVERIFY(guestWaits > 0);

        // 延迟恢复后回落（最小余量充足时直接下调到位，量化噪声允许 ±1–2 帧）。
        host.setTestSendDelay(0);
        QTRY_VERIFY_WITH_TIMEOUT(host.inputDelayFrames() <= 4, 8000);
        QVERIFY2(host.inputDelayFrames() < hostDelayMax,
                 qPrintable(QStringLiteral("delay did not come down: %1 (max %2)")
                                .arg(host.inputDelayFrames()).arg(hostDelayMax)));
        pump.stop();

        // 两端引擎帧号连续且状态校验一致。
        QElapsedTimer guard;
        guard.start();
        while (hostEngine.frame != guestEngine.frame && guard.elapsed() < 3000) {
            QTest::qWait(2);
            Input p, al;
            quint64 t = 0;
            if (hostEngine.frame < guestEngine.frame) {
                while (host.tryStep(hostLocal, &p, &al, &t))
                    hostEngine.step(p, al);
            } else {
                while (guest.tryStep(guestLocal, &p, &al, &t))
                    guestEngine.step(p, al);
            }
        }
        QCOMPARE(tickMismatch, false);
        QCOMPARE(hostEngine.frame, guestEngine.frame);
        QCOMPARE(hostEngine.stateChecksum(), guestEngine.stateChecksum());
        QVERIFY(!hostDesync);
        QVERIFY(!guestDesync);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        host.abort();
        guest.abort();
    }

    void serverLockstep()
    {
        const QString javac = QStandardPaths::findExecutable(QStringLiteral("javac"));
        const QString java = QStandardPaths::findExecutable(QStringLiteral("java"));
        if (javac.isEmpty() || java.isEmpty())
            QSKIP("JDK not available for relay test");
        QTemporaryDir classes;
        QVERIFY(classes.isValid());
        const QString source = QStringLiteral(QT_TESTCASE_SOURCEDIR "/server/LunarRelay.java");
        QVERIFY2(QFile::exists(source), qPrintable(source));
        QProcess compiler;
        compiler.setProcessChannelMode(QProcess::MergedChannels);
        compiler.start(javac, QStringList{QStringLiteral("-encoding"), QStringLiteral("UTF-8"),
                                          QStringLiteral("-d"), classes.path(), source});
        QVERIFY(compiler.waitForFinished(30000));
        QVERIFY2(compiler.exitCode() == 0, compiler.readAllStandardOutput().constData());

        QTcpServer probe;
        QVERIFY(probe.listen(QHostAddress::LocalHost, 0));
        const quint16 port = probe.serverPort();
        probe.close();

        QProcess relay;
        relay.setProcessChannelMode(QProcess::MergedChannels);
        relay.start(java, QStringList{QStringLiteral("-cp"), classes.path(),
                                      QStringLiteral("LunarRelay"), QString::number(port)});
        QVERIFY(relay.waitForStarted(5000));
        auto stopRelay = qScopeGuard([&] {
            if (relay.state() != QProcess::NotRunning) {
                relay.terminate();
                if (!relay.waitForFinished(3000)) {
                    relay.kill();
                    relay.waitForFinished();
                }
            }
        });
        QByteArray banner;
        QElapsedTimer startup;
        startup.start();
        while (!banner.contains("listening") && startup.elapsed() < 5000) {
            if (relay.waitForReadyRead(200))
                banner += relay.readAllStandardOutput();
        }
        QVERIFY2(banner.contains("listening"), banner.constData());

        OnlineSession host;
        OnlineSession guest;
        OnlineConfig requested;
        requested.allyDurability = 4;
        requested.allyRespawnSeconds = 6;
        QString roomCode;
        bool hostMatched = false, guestMatched = false;
        OnlineConfig hostConfig, guestConfig;
        QStringList errors;
        connect(&host, &OnlineSession::roomCreated, &host,
                [&](const QString &code) { roomCode = code; });
        connect(&host, &OnlineSession::matched, &host,
                [&](const OnlineConfig &config, bool) { hostConfig = config; hostMatched = true; });
        connect(&guest, &OnlineSession::matched, &guest,
                [&](const OnlineConfig &config, bool) { guestConfig = config; guestMatched = true; });
        connect(&host, &OnlineSession::error, &host,
                [&](const QString &message) { errors << "host: " + message; });
        connect(&guest, &OnlineSession::error, &guest,
                [&](const QString &message) { errors << "guest: " + message; });

        QVERIFY(host.hostServer(QStringLiteral("127.0.0.1"), port, requested));
        QTRY_VERIFY_WITH_TIMEOUT(!roomCode.isEmpty(), 3000);
        QVERIFY(guest.joinServer(QStringLiteral("127.0.0.1"), port, roomCode));
        QTRY_VERIFY_WITH_TIMEOUT(guestMatched, 3000);
        QVERIFY(!hostMatched);
        guest.begin();
        QTRY_VERIFY_WITH_TIMEOUT(hostMatched, 3000);
        host.begin();
        QCOMPARE(hostConfig.allyDurability, 4);
        QCOMPARE(hostConfig.allyRespawnSeconds, 6);
        QCOMPARE(guestConfig.allyDurability, 4);
        QCOMPARE(guestConfig.allyRespawnSeconds, 6);
        QCOMPARE(hostConfig.inputDelay, guestConfig.inputDelay);
        QVERIFY(hostConfig.inputDelay > 0);

        GameEngine hostEngine, guestEngine;
        for (GameEngine *engine : {&hostEngine, &guestEngine}) {
            engine->mode = GameMode::DuoOnline;
            engine->allySettings.durability = hostConfig.allyDurability;
            engine->allySettings.respawnFrames = hostConfig.allyRespawnSeconds * GameEngine::Fps;
            engine->reset();
        }
        Input hostLocal;
        hostLocal.left = true;
        Input guestLocal;
        guestLocal.right = true;
        guestLocal.slow = true;
        int hostSteps = 0, guestSteps = 0;
        QElapsedTimer timer;
        timer.start();
        while ((hostSteps < 30 || guestSteps < 30) && timer.elapsed() < 5000 && errors.isEmpty()) {
            QTest::qWait(1);
            Input player, ally;
            quint64 tick = 0;
            if (hostSteps < 30 && host.tryStep(hostLocal, &player, &ally, &tick)) {
                QCOMPARE(tick, quint64(hostSteps));
                hostEngine.step(player, ally);
                ++hostSteps;
            }
            if (guestSteps < 30 && guest.tryStep(guestLocal, &player, &ally, &tick)) {
                QCOMPARE(tick, quint64(guestSteps));
                guestEngine.step(player, ally);
                ++guestSteps;
            }
        }
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QCOMPARE(hostSteps, 30);
        QCOMPARE(guestSteps, 30);
        QCOMPARE(hostEngine.frame, 30);
        QCOMPARE(guestEngine.frame, 30);
        QCOMPARE(hostEngine.stateChecksum(), guestEngine.stateChecksum());
        host.abort();
        guest.abort();
    }
};

QTEST_GUILESS_MAIN(NetworkTest)
#include "NetworkTest.moc"
