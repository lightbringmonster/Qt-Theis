#include "MainWindow.h"
#include "AutoPlay.h"
#include <QApplication>
#include <QDir>
#include <QFontDatabase>
#include <QSlider>
#include <QTableView>
#include <QTemporaryDir>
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
            click(w,3);
            QCOMPARE(w.page,W::About);
            shot(w,"02-about");
            QTest::keyClick(&w,Qt::Key_Escape);
            click(w,1);
            QCOMPARE(w.model.rowCount(),0);
            shot(w,"03-empty");
            click(w,5);
            w.resize(924,540);
            click(w,2);
            QCOMPARE(w.page,W::Settings);
            shot(w,"04-scaled");
            QTest::keyClick(&w,Qt::Key_Right);
            QCOMPARE(w.sliders[0]->value(),40);
            click(w,2);
            QTRY_VERIFY(w.isFullScreen());
            shot(w,"05-fullscreen");
            click(w,2);
            QTRY_VERIFY(!w.isFullScreen());
            click(w,3);
            QVERIFY(w.game->showFps);
            click(w,4);
            QCOMPARE(w.sliders[0]->value(),35);
            QVERIFY(!w.game->showFps);
            w.resize(1008,756);
            w.sliders[1]->setValue(42);
            click(w,3);
            shot(w,"06-settings");
            click(w,5);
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
            click(w,5);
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
            click(w,1);
            QCOMPARE(w.page,W::Home);
        }
        W w(dir.path());
        openWindow(w);
        click(w,1);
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
        click(w,1);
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
    // 宽屏留边和菜单点击都要遵守 4:3 画布，放大后键盘与鼠标仍共用五个入口。
    void centeredHome()
    {
        QTemporaryDir dir;
        W w(dir.path());
        openWindow(w);
        QCOMPARE(w.itemCount(),5);
        for (const auto &size : {QSize(1280,720), QSize(672,504), QSize(900,800)}) {
            w.resize(size);
            QCoreApplication::processEvents();
            const auto t = w.layoutTransform();
            for (int i=0; i<5; ++i) {
                const auto bounds = t.mapRect(w.itemRect(i));
                QVERIFY(std::abs(bounds.center().x()-w.menu->width()*0.5)<0.01);
                QVERIFY(w.menu->rect().contains(bounds.toRect()));
                if (i>0) QVERIFY(!w.itemRect(i).intersects(w.itemRect(i-1)));
            }
            QTest::mouseClick(w.menu,Qt::LeftButton,Qt::NoModifier,{4,4});
            QCOMPARE(w.page, W::Home);
            click(w,3);
            QCOMPARE(w.page,W::About);
            QTest::keyClick(&w,Qt::Key_Escape);
        }
        w.resize(1008,756);
        QTest::keyClick(&w,Qt::Key_Up);
        QCOMPARE(w.cursor,4);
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
        click(w,4);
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

    // 在多次换页后确认所有输入都已释放，长按 X 只消耗一张符卡。
    void transitions()
    {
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
        click(w,1);
        QCOMPARE(w.page,W::Records);
        QCOMPARE(w.model.rowCount(),0);
    }
};

QTEST_MAIN(UiTest)
#include "UiTest.moc"
