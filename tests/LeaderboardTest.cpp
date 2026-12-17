#include "LeaderboardClient.h"
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QProcess>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QtTest>

namespace {
bool isPython3(const QString &path)
{
    QProcess probe;
    probe.start(path, QStringList{QStringLiteral("-c"),
                                  QStringLiteral("import sys; print(sys.version_info[0])")});
    if (!probe.waitForFinished(3000)) {
        probe.kill();
        probe.waitForFinished();
        return false;
    }
    return probe.exitCode() == 0
        && QString::fromLatin1(probe.readAllStandardOutput()).trimmed() == QStringLiteral("3");
}

QString pythonExecutable()
{
    const QString configured = qEnvironmentVariable("LUNAR_PYTHON").trimmed();
    if (!configured.isEmpty() && QFileInfo(configured).isExecutable() && isPython3(configured))
        return configured;
    // Windows 上的 python3 经常是应用商店占位程序，优先检查真实存在的 python。
    const QStringList names = {
#ifdef Q_OS_WIN
        QStringLiteral("python"), QStringLiteral("python3")
#else
        QStringLiteral("python3"), QStringLiteral("python")
#endif
    };
    for (const QString &name : names) {
        const QString path = QStandardPaths::findExecutable(name);
        if (!path.isEmpty() && isPython3(path))
            return path;
    }
    return {};
}
}

class LeaderboardTest : public QObject {
    Q_OBJECT

private slots:
    void accountAndRanking()
    {
        const QString python = pythonExecutable();
        if (python.isEmpty())
            QSKIP("Python 3 not available for leaderboard test");
        const QString source = QStringLiteral(QT_TESTCASE_SOURCEDIR) + "/server/lunar_leaderboard.py";
        QVERIFY2(QFile::exists(source), qPrintable(source));
        QTemporaryDir data;
        QVERIFY(data.isValid());
        QTcpServer probe;
        QVERIFY(probe.listen(QHostAddress::LocalHost, 0));
        const quint16 port = probe.serverPort();
        probe.close();

        QProcess server;
        server.setProcessChannelMode(QProcess::MergedChannels);
        server.start(python, QStringList{
            QStringLiteral("-u"), source, QStringLiteral("--host"), QStringLiteral("127.0.0.1"),
            QStringLiteral("--port"), QString::number(port), QStringLiteral("--db"),
            data.filePath(QStringLiteral("leaderboard.sqlite3"))});
        QVERIFY(server.waitForStarted(5000));
        auto stop = qScopeGuard([&] {
            if (server.state() != QProcess::NotRunning) {
                server.terminate();
                if (!server.waitForFinished(3000)) {
                    server.kill();
                    server.waitForFinished();
                }
            }
        });
        QByteArray banner;
        QElapsedTimer timer;
        timer.start();
        while (!banner.contains("LunarLeaderboard listening") && timer.elapsed() < 5000) {
            if (server.waitForReadyRead(200))
                banner += server.readAllStandardOutput();
        }
        QVERIFY2(banner.contains("LunarLeaderboard listening"), banner.constData());

        LeaderboardClient client(nullptr);
        client.setBaseUrl(QUrl(QStringLiteral("http://127.0.0.1:%1").arg(port)));

        bool done = false, ok = false;
        QString message;
        auto reset = [&] { done = false; ok = false; message.clear(); };

        client.registerAccount(QStringLiteral("alice"), QStringLiteral("secret123"),
                               [&](bool success, const QString &text) {
            done = true; ok = success; message = text;
        });
        QTRY_VERIFY_WITH_TIMEOUT(done, 8000);
        QVERIFY2(ok, qPrintable(message));
        QVERIFY(client.isLoggedIn());
        QCOMPARE(client.username(), QStringLiteral("alice"));

        QVector<LeaderboardEntry> entries;
        reset();
        client.fetchLeaderboard([&](bool success, const QVector<LeaderboardEntry> &list,
                                    const QString &text) {
            done = true; ok = success; entries = list; message = text;
        });
        QTRY_VERIFY_WITH_TIMEOUT(done, 8000);
        QVERIFY2(ok, qPrintable(message));
        QVERIFY(entries.isEmpty());

        bool improved = false;
        int bestScore = 0, rank = 0;
        reset();
        client.uploadScore(100, false, 1, 2, 0, 5000,
                           [&](bool success, bool imp, int best, int place, const QString &text) {
            done = true; ok = success; improved = imp; bestScore = best; rank = place; message = text;
        });
        QTRY_VERIFY_WITH_TIMEOUT(done, 8000);
        QVERIFY2(ok, qPrintable(message));
        QVERIFY(improved);
        QCOMPARE(bestScore, 100);
        QCOMPARE(rank, 1);

        reset();
        client.uploadScore(900, true, 10, 20, 2, 10000,
                           [&](bool success, bool imp, int best, int place, const QString &text) {
            done = true; ok = success; improved = imp; bestScore = best; rank = place; message = text;
        });
        QTRY_VERIFY_WITH_TIMEOUT(done, 8000);
        QVERIFY2(ok, qPrintable(message));
        QVERIFY(improved);
        QCOMPARE(bestScore, 900);

        reset();
        client.uploadScore(500, false, 5, 5, 0, 7000,
                           [&](bool success, bool imp, int best, int place, const QString &text) {
            done = true; ok = success; improved = imp; bestScore = best; rank = place; message = text;
        });
        QTRY_VERIFY_WITH_TIMEOUT(done, 8000);
        QVERIFY2(ok, qPrintable(message));
        QVERIFY(!improved);
        QCOMPARE(bestScore, 900);

        reset();
        client.fetchLeaderboard([&](bool success, const QVector<LeaderboardEntry> &list,
                                    const QString &text) {
            done = true; ok = success; entries = list; message = text;
        });
        QTRY_VERIFY_WITH_TIMEOUT(done, 8000);
        QVERIFY2(ok, qPrintable(message));
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries[0].username, QStringLiteral("alice"));
        QCOMPARE(entries[0].score, 900);
        QVERIFY(entries[0].cleared);

        reset();
        client.logout([&](bool success, const QString &text) {
            done = true; ok = success; message = text;
        });
        QTRY_VERIFY_WITH_TIMEOUT(done, 8000);
        QVERIFY2(ok, qPrintable(message));
        QVERIFY(!client.isLoggedIn());

        reset();
        client.login(QStringLiteral("alice"), QStringLiteral("wrong-password"),
                     [&](bool success, const QString &text) {
            done = true; ok = success; message = text;
        });
        QTRY_VERIFY_WITH_TIMEOUT(done, 8000);
        QVERIFY(!ok);

        reset();
        client.registerAccount(QStringLiteral("bob"), QStringLiteral("secret123"),
                               [&](bool success, const QString &text) {
            done = true; ok = success; message = text;
        });
        QTRY_VERIFY_WITH_TIMEOUT(done, 8000);
        QVERIFY2(ok, qPrintable(message));
        reset();
        client.uploadScore(1200, true, 20, 30, 1, 12000,
                           [&](bool success, bool imp, int best, int place, const QString &text) {
            done = true; ok = success; improved = imp; bestScore = best; rank = place; message = text;
        });
        QTRY_VERIFY_WITH_TIMEOUT(done, 8000);
        QVERIFY2(ok, qPrintable(message));
        QVERIFY(improved);
        QCOMPARE(bestScore, 1200);

        reset();
        client.fetchLeaderboard([&](bool success, const QVector<LeaderboardEntry> &list,
                                    const QString &text) {
            done = true; ok = success; entries = list; message = text;
        });
        QTRY_VERIFY_WITH_TIMEOUT(done, 8000);
        QVERIFY2(ok, qPrintable(message));
        QCOMPARE(entries.size(), 2);
        QCOMPARE(entries[0].username, QStringLiteral("bob"));
        QCOMPARE(entries[0].rank, 1);
        QCOMPARE(entries[1].username, QStringLiteral("alice"));
        QCOMPARE(entries[1].rank, 2);
    }
};

QTEST_GUILESS_MAIN(LeaderboardTest)
#include "LeaderboardTest.moc"
