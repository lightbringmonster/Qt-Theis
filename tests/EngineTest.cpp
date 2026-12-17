#include "AutoPlay.h"
#include "AllyAI.h"
#include "BulletPattern.h"
#include <QElapsedTimer>
#include <QtTest/QtTest>
#include <cmath>

// 正式程序不链接此类。边界条件直接构造局面，整局测试只提交按键。
class EngineTest : public QObject {
    Q_OBJECT
private slots:
    void movementAndFire()
    {
        GameEngine e;
        const QVector2D start = e.player;
        Input keys;
        keys.up = keys.right = keys.slow = true;
        e.step(keys);
        QVERIFY(e.slow && e.player.x() > start.x() && e.player.y() < start.y());
        QVERIFY(std::abs((e.player - start).length() - 2.f) < 0.001f);
        QCOMPARE(e.shots.size(), 2);
        for (int i = 0; i < 5; ++i)
            e.step(keys);
        QCOMPARE(e.shots.size(), 4);
        const auto released = e.player;
        e.step({});
        QCOMPARE(e.player, released);
        QVERIFY(!e.slow && !e.sounds.contains("shot"));
        keys.slow = false;
        for (int i = 0; i < 185; ++i)
            e.step(keys);
        QCOMPARE(e.player, QVector2D(526, 24));
        for (const auto &shot : e.shots)
            QVERIFY(shot.pos.y() >= -24);
    }

    void automaticFire()
    {
        GameEngine e;
        // 不发任何按键也应从第一帧起连射，每秒 12 次，每次两枚符札。
        int volleys = 0;
        for (int i = 0; i < GameEngine::Fps; ++i) {
            e.step({});
            QCOMPARE(e.sounds.contains("shot"), i % 5 == 0);
            volleys += e.sounds.count("shot");
            if (!i) QCOMPARE(e.shots.size(), 2);
        }
        QCOMPARE(volleys, 12);
        e.reset();
        QVERIFY(e.shots.isEmpty());
        e.step({});
        QCOMPARE(e.shots.size(), 2);
    }

    void hitBoundary()
    {
        // 半径 6 的玩家与半径 4 的圆弹在中心距离 10 处相切。
        GameEngine e;
        e.bullets.append({e.player + QVector2D(10.1f, 0), {}});
        e.step({});
        QCOMPARE(e.lives, 3);
        QCOMPARE(e.graze, 1);
        e.bullets.front().pos = e.player + QVector2D(10, 0);
        e.step({});
        QCOMPARE(e.lives, 2);
        QCOMPARE(e.graze, 1);
    }

    void grazeAndDamage()
    {
        GameEngine e;
        e.bullets.append({e.player + QVector2D(15, 0), {}});
        e.step({});
        QCOMPARE(e.graze, 1);
        QCOMPARE(e.score, 50);
        e.step({});
        QCOMPARE(e.graze, 1);
        QCOMPARE(e.score, 50);
        // 相切算受击，叠在一起的两颗子弹也只能扣一命。
        e.bullets.append({e.player + QVector2D(10, 0), {}});
        e.bullets.append({e.player, {}});
        e.step({});
        QCOMPARE(e.lives, 2);
        QCOMPARE(e.invincible, 150);
        QVERIFY(e.bullets.isEmpty());
        e.bullets.append({e.player, {}});
        for (int i = 0; i < 149; ++i)
            e.step({});
        QCOMPARE(e.lives, 2);
        e.step({});
        QCOMPARE(e.lives, 1);
    }

    void spellAndReset()
    {
        GameEngine e;
        Input spell;
        spell.bomb = true;
        for (int remaining = 2; remaining >= 0; --remaining) {
            e.bullets.append({e.player, {}});
            e.step(spell);
            QCOMPARE(e.bombs, remaining);
            QVERIFY(e.bullets.isEmpty() && e.flash && e.sounds.contains("spell"));
            for (int k = 0; k < 24; ++k)
                e.step({});
        }
        e.bullets.append({e.player, {}});
        e.step(spell);
        QCOMPARE(e.bombs, 0);
        QVERIFY(!e.bullets.isEmpty() && !e.sounds.contains("spell"));
        e.reset();
        QCOMPARE(e.frame, 0);
        QCOMPARE(e.bombs, 3);
        QCOMPARE(e.lives, 3);
        QVERIFY(e.enemies.isEmpty() && e.bullets.isEmpty() && e.particles.isEmpty());
    }

    void patterns()
    {
        using BulletPattern::Pattern;
        constexpr int counts[] = {20, 7, 3, 5, 14, 60, 9, 24, 50, 16, 20, 80};
        QSet<Shape> shapes;
        QSet<int> colors;
        for (int p = 0; p <= int(Pattern::Polar); ++p) {
            QVector<Bullet> bullets;
            BulletPattern::spawn(bullets, Pattern(p), {200, 100}, {120, 520}, 1);
            QCOMPARE(bullets.size(), counts[p]);
            for (const auto &b : bullets) {
                QVERIFY(b.radius > 0 && b.vel.length() > 0 && b.vel.length() < 4);
                QVERIFY(b.color >= 0 && b.color < 8);
                shapes.insert(b.shape);
                colors.insert(b.color);
                if (Pattern(p) == Pattern::Aimed)
                    QVERIFY((b.vel.normalized() - QVector2D(-80, 420).normalized()).length() < 0.001f);
            }
        }
        QCOMPARE(shapes.size(), int(Shape::Count));
        QCOMPARE(colors.size(), 8);
    }

    void trajectoriesAndCleanup()
    {
        GameEngine e;
        e.bullets.append({e.player, {0, 1}, Shape::Halo, 7, 6, Motion::Delayed});
        e.bullets.append({{100, 120}, {0, 1}, Shape::Butterfly, 3, 5, Motion::Wave});
        e.bullets.append({{-32, 100}, {-1, 0}});
        e.bullets.append({{80, 120}, {}, Shape::Orb, 1, 4, Motion::Straight, 600});
        e.step({});
        QCOMPARE(e.bullets.size(), 2);
        QVERIFY(e.bullets[1].pos.x() > 100);
        for (int i = 1; i < GameEngine::Delay; ++i)
            e.step({});
        QCOMPARE(e.bullets.first().pos, e.player);
        QCOMPARE(e.lives, 3);
        e.step({});
        QCOMPARE(e.lives, 2);
    }

    void fullRuns()
    {
        GameEngine e;
        while (!e.finished && e.frame < 60 * GameEngine::Fps)
            e.step({});
        QVERIFY(e.finished && !e.cleared && !e.lives);
        const int loss = e.frame;
        e.step(autoPlay(e));
        QCOMPARE(e.frame, loss);

        e.reset();
        int peaks[4] = {};
        int phase = 0;
        while (!e.finished && e.frame < 300 * GameEngine::Fps) {
            e.step(autoPlay(e));
            if (e.phase != phase) {
                QCOMPARE(e.phase, phase + 1);
                QCOMPARE(e.bossHp, (3 - phase) * GameEngine::BossLife / 3);
                QVERIFY(e.phaseFrame == 0 && e.bullets.isEmpty() && e.enemies.isEmpty());
                QVERIFY(e.sounds.contains("phase"));
                phase = e.phase;
                qInfo() << "phase" << phase << "frame" << e.frame;
            }
            peaks[phase] = std::max(peaks[phase], int(e.bullets.size()));
            if (e.particles.size() > 180 || e.shots.size() > 30 || e.enemies.size() > 10)
                QFAIL("entity count exceeded the expected bound");
        }
        QVERIFY(e.finished && e.cleared && e.lives > 0);
        QVERIFY(e.sounds.contains("clear") && e.bossHp == 0 && e.phase == 3);
        QVERIFY(e.frame >= 180 * GameEngine::Fps && e.kills > 1 && e.score > 0);
        qInfo() << "loss/clear frames" << loss << e.frame << "score/kills/graze"
                << e.score << e.kills << e.graze << "peak bullets per section"
                << peaks[0] << peaks[1] << peaks[2] << peaks[3];
        const int finalScore = e.score;
        e.step(autoPlay(e));
        QVERIFY(e.sounds.isEmpty() && e.score == finalScore);
    }

    void denseLogic()
    {
        // 额外注入 1200 颗在场移动弹，保留普通关逻辑。分离绘制和计时器开销。
        qint64 ns = 0;
        constexpr int runs = 10, steps = 300;
        for (int run = 0; run < runs; ++run) {
            GameEngine e;
            for (int i = 0; i < 1200; ++i)
                e.bullets.append({QVector2D(32 + i % 40 * 12, 12 + i / 40 * 6), {0, 1.25f}});
            QElapsedTimer timer;
            timer.start();
            for (int f = 0; f < steps; ++f)
                e.step({});
            ns += timer.nsecsElapsed();
            QVERIFY(e.bullets.size() >= 1200 && e.lives == 3);
        }
        qInfo() << "1200+ bullets, logic only, mean ms/step" << ns / (1e6 * runs * steps);
    }

    void allyDuo()
    {
        GameEngine e;
        e.mode = GameMode::DuoLocal;
        e.allySettings.durability = 2;
        e.allySettings.respawnFrames = 120;
        e.reset();
        QVERIFY(e.ally.active);
        QCOMPARE(e.ally.durability, 2);
        QCOMPARE(e.lives, 3);

        LocalRuleAI ai;
        bool allyShot = false;
        for (int i = 0; i < 40; ++i) {
            e.step({}, ai.next(e));
            for (const auto &shot : e.shots)
                allyShot |= shot.ally;
        }
        QVERIFY(allyShot);

        // 友机受击只消耗自己的耐久；玩家生命和擦弹不受影响。
        e.bullets.clear();
        e.ally.pos = {240, 600};
        e.bullets.append({e.ally.pos, {}});
        e.step({}, {});
        QCOMPARE(e.ally.durability, 1);
        QCOMPARE(e.lives, 3);
        QCOMPARE(e.graze, 0);
        QVERIFY(e.ally.invincible > 0);

        // 无敌期间不会因为同一位置的子弹连续扣耐久。
        e.bullets.append({e.ally.pos, {}});
        e.step({}, {});
        QCOMPARE(e.ally.durability, 1);

        // 耐久归零后友机退场，玩家仍可继续游戏，并且只按配置的帧数等待。
        e.ally.invincible = 0;
        e.bullets.append({e.ally.pos, {}});
        e.step({}, {});
        QCOMPARE(e.ally.durability, 0);
        QVERIFY(!e.ally.active);
        QCOMPARE(e.ally.respawn, 120);
        QCOMPARE(e.lives, 3);

        e.invincible = 10000; // 倒计时期间用无敌隔离与友机无关的弹幕
        for (int i = 0; i < 119; ++i)
            e.step({}, {});
        QVERIFY(!e.ally.active);
        e.step({}, {});
        QVERIFY(e.ally.active);
        QCOMPARE(e.ally.durability, 2);
        QVERIFY(e.ally.invincible > 0);

        // 单机路径不启用友机，也不把玩家子弹标记为友机弹。
        GameEngine single;
        single.reset();
        QCOMPARE(single.mode, GameMode::Single);
        single.step({});
        QVERIFY(!single.ally.active);
        for (const auto &shot : single.shots)
            QVERIFY(!shot.ally);
    }

    void duoAutoplay()
    {
        GameEngine e;
        e.mode = GameMode::DuoLocal;
        e.reset();
        LocalRuleAI ai;
        while (!e.finished && e.frame < 300 * GameEngine::Fps)
            e.step(autoPlay(e), ai.next(e));
        QVERIFY(e.finished);
        QVERIFY(e.cleared);
    }
};

QTEST_GUILESS_MAIN(EngineTest)
#include "EngineTest.moc"
