#include "MainWindow.h"
#include "Artwork.h"
#include "AutoPlay.h"
#include "LLMAI.h"
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFontDatabase>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QSlider>
#include <QTableView>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>
#include <algorithm>

// 所有对局只进入临时目录，关闭测试后自动清理。环境变量仅供导出验收截图。
class UiTest : public QObject {
    Q_OBJECT
    using W = MainWindow;
    const QString folder = qEnvironmentVariable("LUNAR_SHOTS");
    void shot(W &w, QString name)
    {
        if (folder.isEmpty()) return;
        QVERIFY(QDir().mkpath(folder));
        if (w.page != W::Playing) QTest::qWait(w.page == W::Result ? 850 : 340);
        QVERIFY(w.grab().save(folder + "/" + name + ".png"));
    }
    // 用逻辑中心点反算屏幕位置，同时验证绘制和鼠标响应的缩放约定。
    void click(W &w, int index)
    {
        const auto pos = w.layoutTransform().map(w.itemRect(index).center()).toPoint();
        QTest::mouseClick(w.menu,Qt::LeftButton,Qt::NoModifier,pos);
    }
    void openWindow(W &w)
    {
        w.resize(1008,756);
        w.show();
        QTest::qWait(100);
        QVERIFY(w.isVisible());
        QVERIFY(w.warning.isEmpty());
        QVERIFY(!w.art.isNull());
        w.audio.setVolumes(0,0);
    }

private slots:
    void initTestCase()
    {
#ifdef Q_OS_WIN
        // 离屏平台没有系统字库索引，只加载本机所需字体供界面截图使用。
        if (QGuiApplication::platformName() == "offscreen") {
            const QString dir = qEnvironmentVariable("WINDIR") + "/Fonts/";
            for (const auto &file : QStringList{"msyh.ttc","msyhbd.ttc","simkai.ttf","georgia.ttf",
                                                  "georgiab.ttf","BOOKOSB.TTF","cambria.ttc","cambriab.ttf"})
                if (QFile::exists(dir + file)) QFontDatabase::addApplicationFont(dir + file);
        }
#endif
    }

    void controls()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        {
            W w(dir.path());
            openWindow(w);
            shot(w,"01-menu");
            click(w,5);
            QCOMPARE(w.page,W::About);
            shot(w,"02-about");
            QTest::keyClick(&w,Qt::Key_Escape);
            click(w,3);
            QCOMPARE(w.model.rowCount(),0);
            shot(w,"03-empty");
            click(w,5);
            w.resize(924,540);
            click(w,4);
            QCOMPARE(w.page,W::Settings);
            shot(w,"04-scaled");
            QTest::keyClick(&w,Qt::Key_Right);
            QCOMPARE(w.sliders[0]->value(),40);
            click(w,5);
            QTRY_VERIFY(w.isFullScreen());
            shot(w,"05-fullscreen");
            click(w,5);
            QTRY_VERIFY(!w.isFullScreen());
            click(w,6);
            QVERIFY(w.game->showFps);
            click(w,8);
            QCOMPARE(w.sliders[0]->value(),35);
            QVERIFY(!w.game->showFps);
            w.resize(1008,756);
            w.sliders[1]->setValue(42);
            click(w,6);
            shot(w,"06-settings");
            click(w,9);
            w.audio.setVolumes(0,0);
            QTest::keyClick(&w,Qt::Key_Z);
            QCOMPARE(w.page,W::Playing);
            QTest::keyPress(&w,Qt::Key_Right);
            QTest::keyPress(&w,Qt::Key_Shift);
            QTest::keyPress(&w,Qt::Key_X);
            auto &e = w.game->engine;
            QTRY_VERIFY(e.frame >= 8);
            QVERIFY(e.slow && e.player.x() > 270 && !e.shots.isEmpty());
            QCOMPARE(e.bombs,2);
            QTest::keyRelease(&w,Qt::Key_X);
            QTest::keyRelease(&w,Qt::Key_Right);
            const auto x = e.player.x();
            QTest::qWait(70);
            QCOMPARE(e.player.x(),x);
            QTest::keyClick(&w,Qt::Key_Escape);
            QCOMPARE(w.page,W::Paused);
            const int frame = e.frame;
            const auto pausedShots = e.shots.size();
            QVERIFY(w.held.isEmpty());
            shot(w,"07-paused");
            click(w,2);
            QCOMPARE(w.page,W::Settings);
            QTest::qWait(100);
            click(w,9);
            QCOMPARE(w.page,W::Paused);
            QCOMPARE(e.frame,frame);
            QCOMPARE(e.shots.size(),pausedShots);
            QTest::keyClick(&w,Qt::Key_Return);
            QTRY_VERIFY(e.frame >= frame + GameEngine::ShotInterval);
            QVERIFY(!e.shots.isEmpty() && w.held.isEmpty());
            QVERIFY(!e.slow);
            QTest::keyPress(&w,Qt::Key_A);
            QWidget other;
            other.show();
            other.activateWindow();
            QTRY_COMPARE(w.page,W::Paused);
            QVERIFY(w.held.isEmpty());
            other.close();
            w.activateWindow();
            click(w,1);
            QCOMPARE(e.frame,0);
            QCOMPARE(w.stats.total,0);
            QTest::keyClick(&w,Qt::Key_Escape);
            click(w,3);
            QCOMPARE(w.page,W::Home);
            QCOMPARE(w.db.stats().total,0);
        }
        W reopened(dir.path());
        QCOMPARE(reopened.sliders[1]->value(),42);
        QVERIFY(reopened.game->showFps);
    }

    void networkMenu()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        W w(dir.path());
        openWindow(w);
        click(w,1);
        QCOMPARE(w.page,W::Network);
        QVERIFY(w.networkPage->isVisible());
        QVERIFY(!w.leaderboardPage->isVisible());
        shot(w,"19-network-page");
        QTest::keyClick(&w,Qt::Key_Escape);
        QCOMPARE(w.page,W::Home);
        QVERIFY(!w.online->isActive());
    }

    void leaderboardMenu()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        W w(dir.path());
        openWindow(w);
        click(w,2);
        QCOMPARE(w.page,W::Leaderboard);
        QVERIFY(w.leaderboardPage->isVisible());
        shot(w,"20-leaderboard-page");
        QTest::keyClick(&w,Qt::Key_Escape);
        QCOMPARE(w.page,W::Home);
    }

    void uploadPrompt()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        W w(dir.path());
        openWindow(w);
        w.startGame();
        w.pulse.stop();
        w.game->engine.finished = true;
        w.finishGame();
        QCOMPARE(w.page,W::Result);
        QCOMPARE(w.itemCount(),3);
        click(w,1);
        QCOMPARE(w.page,W::Leaderboard);
        QVERIFY(w.leaderboard->isLoggedIn() == false);
        QVERIFY(w.leaderboardUploadPending);
        QTest::keyClick(&w,Qt::Key_Escape);
        QCOMPARE(w.page,W::Home);
        QVERIFY(!w.leaderboardUploadPending);
    }

    void onlineGame()
    {
        QTemporaryDir dir1, dir2;
        QVERIFY(dir1.isValid() && dir2.isValid());
        W host(dir1.path()), guest(dir2.path());
        openWindow(host);
        openWindow(guest);
        OnlineConfig requested;
        requested.allyDurability = 3;
        requested.allyRespawnSeconds = 5;
        QString roomCode;
        bool hostMatched = false, guestMatched = false;
        QStringList errors;
        connect(host.online, &OnlineSession::roomCreated, &host,
                [&](const QString &code) { roomCode = code; });
        connect(host.online, &OnlineSession::error, &host,
                [&](const QString &message) { errors << "host: " + message; });
        connect(guest.online, &OnlineSession::error, &guest,
                [&](const QString &message) { errors << "guest: " + message; });
        connect(host.online, &OnlineSession::matched, &host,
                [&](const OnlineConfig &config, bool) {
            hostMatched = true;
            QTimer::singleShot(0, &host, [&host, config] { host.startOnlineGame(config); });
        });
        connect(guest.online, &OnlineSession::matched, &guest,
                [&](const OnlineConfig &config, bool) {
            guestMatched = true;
            QTimer::singleShot(0, &guest, [&guest, config] { guest.startOnlineGame(config); });
        });
        QVERIFY(host.online->hostLan(0, requested));
        QTRY_VERIFY_WITH_TIMEOUT(!roomCode.isEmpty(), 3000);
        QVERIFY(guest.online->joinLan(QStringLiteral("127.0.0.1"),
                                     host.online->listeningPort(), roomCode));
        QTRY_VERIFY_WITH_TIMEOUT(hostMatched && guestMatched, 3000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
        QTRY_VERIFY_WITH_TIMEOUT(host.page == W::Playing && guest.page == W::Playing, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(host.game->engine.frame > 10, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(guest.game->engine.frame > 10, 5000);
        QCOMPARE(host.game->engine.mode, GameMode::DuoOnline);
        QCOMPARE(guest.game->engine.mode, GameMode::DuoOnline);
        QVERIFY(host.onlineActive);
        QVERIFY(guest.onlineActive);
        const int paceStart = host.game->engine.frame;
        QElapsedTimer paceClock;
        paceClock.start();
        QTest::qWait(600);
        const int pacedFrames = host.game->engine.frame - paceStart;
        const double pacedFps = pacedFrames * 1000.0 / qMax<qint64>(1, paceClock.elapsed());
        qInfo() << "online frame pacing" << pacedFrames << "frames in"
                << paceClock.elapsed() << "ms =" << pacedFps << "fps";
        QVERIFY2(host.page == W::Playing && guest.page == W::Playing,
                 "online game ended during pacing check");
        QVERIFY2(pacedFps > 50.0,
                 qPrintable(QStringLiteral("online pacing too low: %1 fps").arg(pacedFps)));
        QTest::keyClick(&host, Qt::Key_Escape);
        QCOMPARE(host.page, W::Playing);
        host.pulse.stop();
        guest.pulse.stop();
        host.game->engine.finished = true;
        host.finishGame();
        QCOMPARE(host.page, W::Result);
        QCOMPARE(host.db.stats().total, 0);
        QVERIFY(!host.onlineActive);
        host.onlineActive = false;
        guest.onlineActive = false;
        host.switchTo(W::Home);
        guest.switchTo(W::Home);
        host.online->abort();
        guest.online->abort();
    }

    void aiConfig()
    {
        qunsetenv("LUNAR_LLM_ENDPOINT");
        qunsetenv("LUNAR_LLM_MODEL");
        qunsetenv("LUNAR_LLM_API_KEY");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        W w(dir.path());
        openWindow(w);
        click(w,4);
        QCOMPARE(w.page,W::Settings);

        bool opened = false, masked = false, hasTest = false;
        QTimer::singleShot(0, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            opened = true;
            auto *endpoint = dialog->findChild<QLineEdit *>("llmEndpoint");
            auto *model = dialog->findChild<QLineEdit *>("llmModel");
            auto *key = dialog->findChild<QLineEdit *>("llmApiKey");
            auto *save = dialog->findChild<QPushButton *>("llmSave");
            if (!endpoint || !model || !key || !save)
                return;
            hasTest = dialog->findChild<QPushButton *>("llmTest") != nullptr;
            masked = key->echoMode() == QLineEdit::Password;
            endpoint->setText(QStringLiteral("https://example.test/v1/chat/completions"));
            model->setText(QStringLiteral("qwen3.7-plus"));
            key->setText(QStringLiteral("local-test-key"));
            save->click();
        });
        QTimer safety;
        safety.setSingleShot(true);
        QObject::connect(&safety, &QTimer::timeout, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
                dialog->reject();
        });
        safety.start(3000);
        click(w,7);
        safety.stop();
        QVERIFY(opened);
        QVERIFY(masked);
        QVERIFY(hasTest);
        QCOMPARE(w.prefs.value("llmEndpoint").toString(),
                 QStringLiteral("https://example.test/v1/chat/completions"));
        QCOMPARE(w.prefs.value("llmModel").toString(), QStringLiteral("qwen3.7-plus"));
        QCOMPARE(w.prefs.value("llmApiKey").toString(), QStringLiteral("local-test-key"));
        QCOMPARE(w.aiConfigStatus(), QStringLiteral("已配置"));

        bool cleared = false;
        QTimer::singleShot(0, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto *clear = dialog->findChild<QPushButton *>("llmClear");
            if (!clear)
                return;
            cleared = true;
            clear->click();
        });
        QTimer safetyClear;
        safetyClear.setSingleShot(true);
        QObject::connect(&safetyClear, &QTimer::timeout, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
                dialog->reject();
        });
        safetyClear.start(3000);
        click(w,7);
        safetyClear.stop();
        QVERIFY(cleared);
        QCOMPARE(w.prefs.value("llmApiKey").toString(), QString());
        QCOMPARE(w.aiConfigStatus(), QStringLiteral("未配置"));
    }

    void duoMode()
    {
        qunsetenv("LUNAR_LLM_ENDPOINT");
        qunsetenv("LUNAR_LLM_MODEL");
        qunsetenv("LUNAR_LLM_API_KEY");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        {
            W w(dir.path());
            openWindow(w);
            click(w,4); // 主菜单 -> 设置
            QCOMPARE(w.page,W::Settings);
            click(w,2); // 单人 -> 双人·本地AI
            QCOMPARE(w.gameMode,GameMode::DuoLocal);
            click(w,3);
            QCOMPARE(w.allyDurability,4);
            click(w,4);
            QCOMPARE(w.allyRespawnSeconds,6);
            shot(w,"06b-duo-settings");
            click(w,9); // 设置 -> 主菜单
            QCOMPARE(w.page,W::Home);
            click(w,0);
            QCOMPARE(w.page,W::Playing);
            w.pulse.stop();
            auto &e = w.game->engine;
            QCOMPARE(e.mode,GameMode::DuoLocal);
            QVERIFY(e.ally.active);
            QCOMPARE(e.ally.durability,4);
            QCOMPARE(e.allySettings.respawnFrames,6*GameEngine::Fps);
            for (int i=0;i<60 && !e.finished;++i)
                w.advance(autoPlay(e));
            w.game->update();
            QTest::qWait(60);
            shot(w,"06c-duo-play");
            for (int i=0;i<540 && !e.finished;++i)
                w.advance(autoPlay(e));
            QVERIFY(e.frame >= 600 || e.finished);
            bool allyShot = false;
            for (const auto &shot : e.shots)
                allyShot |= shot.ally;
            QVERIFY(allyShot);
            if (!e.finished) {
                QTest::keyClick(&w,Qt::Key_Escape);
                QCOMPARE(w.page,W::Paused);
                click(w,3);
                QCOMPARE(w.page,W::Home);
            }

            // AI增强模式在没有任何接口配置时也走本地规则，不发起网络请求。
            click(w,4);
            QCOMPARE(w.page,W::Settings);
            click(w,2); // 双人·本地AI -> 双人·AI增强
            QCOMPARE(w.gameMode,GameMode::DuoLLM);
            click(w,9);
            QCOMPARE(w.page,W::Home);
            click(w,0);
            QCOMPARE(w.page,W::Playing);
            w.pulse.stop();
            QCOMPARE(e.mode,GameMode::DuoLLM);
            QVERIFY(!e.allyLine.isEmpty());
            QCOMPARE(w.llm->requestCount(),0);
            const int before = e.frame;
            for (int i=0;i<30 && !e.finished;++i)
                w.advance(autoPlay(e));
            QVERIFY(e.frame > before);
            if (!e.finished) {
                QTest::keyClick(&w,Qt::Key_Escape);
                QCOMPARE(w.page,W::Paused);
                click(w,3);
                QCOMPARE(w.page,W::Home);
            }
        }
        W reopened(dir.path());
        openWindow(reopened);
        QCOMPARE(reopened.gameMode,GameMode::DuoLLM);
        QCOMPARE(reopened.allyDurability,4);
        QCOMPARE(reopened.allyRespawnSeconds,6);
    }

    void completeRuns()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        {
            W w(dir.path());
            openWindow(w);
            click(w,0);
            w.pulse.stop();
            auto &e = w.game->engine;
            for (int i=0;i<3600 && !e.finished;++i) w.advance({});
            QVERIFY(e.finished && !e.cleared);
            QCOMPARE(w.page,W::Result);
            shot(w,"08-failed");
            w.finishGame();
            QCOMPARE(w.db.stats().total,1);
            click(w,0);
            w.pulse.stop();
            int phases = 0;
            while (!e.finished && e.frame<18000) {
                w.advance(autoPlay(e));
                if (e.frame==1958) shot(w,"09-stage");
                if (e.frame==5690) shot(w,"10-rain");
                if (e.phase && e.phaseFrame==45) shot(w,QString("11-intro%1").arg(e.phase));
                if (e.phase && e.phaseFrame==365) {
                    ++phases;
                    shot(w,QString("12-boss%1").arg(e.phase));
                }
            }
            QCOMPARE(phases,3);
            QVERIFY(e.finished && e.cleared);
            QCOMPARE(w.page,W::Result);
            QVERIFY(w.newBest);
            shot(w,"13-clear");
            w.finishGame();
            QCOMPARE(w.db.stats().total,2);
            QCOMPARE(w.db.stats().highScore,e.score);
            click(w,2);
            QCOMPARE(w.page,W::Home);
        }
        W w(dir.path());
        openWindow(w);
        click(w,3);
        QCOMPARE(w.stats.clears,1);
        QCOMPARE(w.model.rowCount(),2);
        click(w,1);
        QCOMPARE(w.model.rowCount(),1);
        QCOMPARE(w.model.data(w.model.index(0,3),Qt::DisplayRole).toString(),QString("通关"));
        click(w,2);
        QCOMPARE(w.model.rowCount(),1);
        QCOMPARE(w.model.data(w.model.index(0,3),Qt::DisplayRole).toString(),QString("失败"));
        click(w,0);
        click(w,3);
        QVERIFY(w.byScore && w.descending);
        shot(w,"14-records");
        click(w,3);
        QVERIFY(!w.descending);
        click(w,4);
        QVERIFY(!w.byScore && w.descending);
        click(w,5);
        click(w,3);
        QCOMPARE(w.model.rowCount(),2);
        w.resize(672,454);
        shot(w,"15-small");
    }

    // 可选长测。保持生产环境的 QTimer 和绘制链路，按实际墙钟时间发送按键。
    void realtime()
    {
        QTemporaryDir dir;
        W w(dir.path());
        openWindow(w);
        w.game->showFps=true;
        auto &e=w.game->engine;
        QElapsedTimer timer;
        QEventLoop loop;
        int last=-1, lastPhase=0, samples=0, fpsSum=0;
        auto input=[&] {
            if (e.finished) { loop.quit(); return; }
            if (last==e.frame) return;
            last=e.frame;
            if (e.phase!=lastPhase) {
                lastPhase=e.phase;
                qInfo()<<"Reached phase"<<e.phase<<"at"<<timer.elapsed()<<"ms";
            }
            if (last>120 && last%60==0) { ++samples; fpsSum+=w.game->fps; }
            const Input next=autoPlay(e);
            auto key=[&](Qt::Key k,bool held) {
                if (held && !w.held.contains(k)) QTest::keyPress(&w,k);
                if (!held && w.held.contains(k)) QTest::keyRelease(&w,k);
            };
            key(Qt::Key_Left,next.left); key(Qt::Key_Right,next.right);
            key(Qt::Key_Up,next.up); key(Qt::Key_Down,next.down);
            key(Qt::Key_Shift,next.slow);
            if (next.bomb) QTest::keyClick(&w,Qt::Key_X);
        };
        connect(&w.pulse,&QTimer::timeout,&loop,input);
        QTimer::singleShot(320000,&loop,&QEventLoop::quit);
        timer.start();
        QTest::keyClick(&w,Qt::Key_Return);
        input();
        loop.exec();
        qInfo()<<"realtime ms"<<timer.elapsed()<<"frame"<<e.frame<<"samples"<<samples
               <<"mean observed FPS"<<fpsSum/double(qMax(1,samples))<<"score"<<e.score<<"lives"<<e.lives;
        QVERIFY(e.finished && e.cleared);
        QCOMPARE(w.db.stats().total,1);
    }

    // 与正式成绩隔离的压力场景。统计包含一次规则更新与一次完整离屏绘制。
    void stress()
    {
        QTemporaryDir dir;
        W w(dir.path());
        openWindow(w);
        w.startGame();
        w.pulse.stop();
        auto &e = w.game->engine;
        for(int i=0;i<7000;++i) e.step(autoPlay(e));
        e.invincible=500;
        QPixmap target(w.game->size());
        for (int count : {350,1200}) {
            QVector<double> samples;
            for (int i=0;i<140;++i) {
                while (e.bullets.size()<count) {
                    const int n=e.bullets.size()+i;
                    e.bullets.append({{float(10+n*47%520), float(18+n*91%660)},
                        {float(n%7-3)*0.25f,1.0f}, Shape(n%9),n%8});
                }
                e.bullets.resize(count);
                QElapsedTimer clock;
                clock.start();
                e.step({});
                w.game->render(&target);
                if (i>=20) samples.append(clock.nsecsElapsed()/1e6);
                if(i==24 && count==1200) shot(w,"16-stress");
            }
            std::sort(samples.begin(),samples.end());
            qInfo()<<"Offscreen, logical size"<<target.size()<<"bullets"<<count
                   <<"median ms"<<samples[60]<<"p95 ms"<<samples[113];
        }
    }
    // 宽屏留边和菜单点击都要遵守 4:3 画布，放大后键盘与鼠标仍共用七个入口。
    void centeredHome()
    {
        QTemporaryDir dir;
        W w(dir.path());
        openWindow(w);
        QCOMPARE(w.itemCount(),7);
        for (const auto &size : {QSize(1280,720), QSize(672,504), QSize(900,800)}) {
            w.resize(size);
            QCoreApplication::processEvents();
            // 宽屏主菜单单独截图：画布 4:3，留边时手绘层的平移量必须生效。
            if (size == QSize(1280,720))
                shot(w,"21-home-wide");
            const auto t = w.layoutTransform();
            for (int i=0; i<7; ++i) {
                const auto bounds = t.mapRect(w.itemRect(i));
                QVERIFY(std::abs(bounds.center().x()-w.menu->width()*0.5)<0.01);
                QVERIFY(w.menu->rect().contains(bounds.toRect()));
                if (i>0) QVERIFY(!w.itemRect(i).intersects(w.itemRect(i-1)));
            }
            QTest::mouseClick(w.menu,Qt::LeftButton,Qt::NoModifier,{4,4});
            QCOMPARE(w.page, W::Home);
            click(w,5);
            QCOMPARE(w.page,W::About);
            QTest::keyClick(&w,Qt::Key_Escape);
        }
        w.resize(1008,756);
        QTest::keyClick(&w,Qt::Key_Up);
        QCOMPARE(w.cursor,6);
        shot(w,"17-menu-exit");
        QTest::keyClick(&w,Qt::Key_Down);
        QCOMPARE(w.cursor,0);
        QTest::keyClick(&w,Qt::Key_Return);
        QCOMPARE(w.page,W::Playing);
        w.pulse.stop();
        // 留出首领正式发弹之前的短暂窗口，用于检查前景识别度。
        while (w.game->engine.frame < GameEngine::StageFrames + GameEngine::Intro-1) {
            QVERIFY(!w.game->engine.finished);
            w.advance(autoPlay(w.game->engine));
        }
        shot(w,"18-boss-aura");
        QTest::keyClick(&w,Qt::Key_Escape);
        click(w,3);
        QCOMPARE(w.db.stats().total,0);
        click(w,6);
        QVERIFY(!w.isVisible());
    }

    // 直接读最终 QRC，以免开发目录中的同名文件掩盖漏打包问题。
    void assets()
    {
        QVERIFY(QFontDatabase::addApplicationFont(":/assets/fonts/title.ttf") >= 0);
        QVERIFY(QFontDatabase::families().contains("Ma Shan Zheng"));
        for (const auto &asset : QStringList{"player","fairy","spirit","guardian","boss"}) {
            const QImage image(":/assets/characters/"+asset+".png");
            QVERIFY2(!image.isNull() && image.hasAlphaChannel(),qPrintable(asset));
            QVERIFY(qAlpha(image.pixel(0,0)) < 10);
            QVERIFY(qAlpha(image.pixel(image.width()/2,image.height()/2)) > 128);
        }
        QVERIFY(!QPixmap(":/assets/icons/moon.png").isNull());
        QVERIFY(!QPixmap(":/assets/backgrounds/menu.jpg").isNull());
        QVERIFY(!QPixmap(":/assets/backgrounds/stage.jpg").isNull());
        QVERIFY(!QPixmap(":/assets/backgrounds/brocade.jpg").isNull());
        QVERIFY(QFile(":/styles/theme.qss").size() > 0);
    }

    // 测量主菜单一次完整重绘的耗时：背景整幅缩放 + 文字路径描边都在每帧重算。
    void menuPaintCost()
    {
        QTemporaryDir dir;
        W w(dir.path());
        openWindow(w);
        w.pulse.stop();
        QPixmap target(w.menu->size());
        // 只画背景：整幅 1008x756 贴图经平滑变换缩放绘制。
        QVector<double> bg;
        for (int i = 0; i < 60; ++i) {
            QElapsedTimer clock;
            clock.start();
            QPixmap frame(w.menu->size());
            frame.fill(QColor("#06091a"));
            QPainter p(&frame);
            p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
            p.setTransform(w.layoutTransform());
            const QRect canvas(QPoint(), Artwork::Canvas);
            const auto size = canvas.size().scaled(w.art.size(), Qt::KeepAspectRatio);
            QRect crop(QPoint(), size);
            crop.moveCenter(w.art.rect().center());
            p.drawPixmap(canvas, w.art, crop);
            p.end();
            QPainter t(&target);
            t.drawPixmap(0, 0, frame);
            t.end();
            if (i >= 10) bg.append(clock.nsecsElapsed() / 1e6);
        }
        std::sort(bg.begin(), bg.end());
        qInfo() << "menu background only median ms" << bg[bg.size()/2];

        // 完整一帧（paintMenu 路径）。
        QVector<double> samples;
        for (int i = 0; i < 60; ++i) {
            QElapsedTimer clock;
            clock.start();
            w.menu->render(&target);
            if (i >= 10)
                samples.append(clock.nsecsElapsed() / 1e6);
        }
        std::sort(samples.begin(), samples.end());
        qInfo() << "menu paint full frame" << target.size()
                << "median ms" << samples[samples.size()/2]
                << "p90 ms" << samples[samples.size()*9/10];
        QVERIFY2(samples[samples.size()/2] < 16.0,
                 qPrintable(QStringLiteral("menu repaint too slow: %1 ms median")
                                .arg(samples[samples.size()/2])));
    }

    // 在多次换页后确认所有输入都已释放，长按 X 只消耗一张符卡。
    void transitions()    {
        QTemporaryDir dir;
        W w(dir.path());
        openWindow(w);
        auto &e=w.game->engine;
        for (int i=0; i<5; ++i) {
            QTest::keyClick(&w,Qt::Key_Return);
            QCOMPARE(w.page,W::Playing);
            QTest::keyPress(&w,Qt::Key_X);
            QTest::keyPress(&w,Qt::Key_A);
            QTRY_VERIFY(e.frame >= (i==0 ? 28 : 2));
            QCOMPARE(e.bombs,2);
            QVERIFY(e.player.x()<270 && !e.shots.isEmpty());
            QTest::keyClick(&w,Qt::Key_Escape);
            QVERIFY(w.held.isEmpty() && !w.bomb);
            click(w,3);
            QCOMPARE(w.page,W::Home);
            QVERIFY(!w.table->isVisible());
        }
        QCOMPARE(w.db.stats().total,0);
        click(w,3);
        QCOMPARE(w.page,W::Records);
        QCOMPARE(w.model.rowCount(),0);
    }
};

QTEST_MAIN(UiTest)
#include "UiTest.moc"
