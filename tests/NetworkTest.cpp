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
        OnlineConfig hostConfig, guestConfig;
        QStringList errors;
        connect(&host, &OnlineSession::roomCreated, &host,
                [&](const QString &code) { roomCode = code; });
        connect(&host, &OnlineSession::matched, &host,
                [&](const OnlineConfig &config, bool) { hostConfig = config; hostMatched = true; });
        connect(&guest, &OnlineSession::matched, &guest,
                [&](const OnlineConfig &config, bool) { guestConfig = config; guestMatched = true; });
        connect(&host, &OnlineSession::desync, &host,
                [&](quint64) { hostDesync = true; });
        connect(&guest, &OnlineSession::desync, &guest,
                [&](quint64) { guestDesync = true; });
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
