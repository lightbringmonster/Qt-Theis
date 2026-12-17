#include "GameEngine.h"
#include "BulletPattern.h"
#include <algorithm>
#include <cmath>

using BulletPattern::Pattern;
constexpr float EnemyRadius = 18, BossRadius = 37;

// 比较距离的平方，圆心距离不大于两半径之和就算接触。
static bool touches(QVector2D a, QVector2D b, float reach)
{
    return (a - b).lengthSquared() <= reach * reach;
}

// 用默认初值一次性还原所有状态，包括私有冷却计数。
void GameEngine::reset()
{
    *this = GameEngine{};
}

// 每次只走一帧，不读取系统时间。暂停时由窗口停止调用。
void GameEngine::step(const Input &input)
{
    sounds.clear();
    if (finished)
        return;
    ++frame;
    ++phaseFrame;
    for (auto &p : particles) {
        p.prev = p.pos;
        p.pos += p.vel;
        --p.life;
    }
    particles.removeIf([](const Particle &p) { return p.life <= 0; });

    movePlayer(input);
    if (frame == StageFrames)
        enterPhase(1);
    if (phase == 0)
        updateEnemies();
    else
        updateBoss();
    updateShots();
    if (!finished)
        updateBullets();
}

// 归一化后斜向与直线等速。子弹间隔和无敌时间都按逻辑帧计。
void GameEngine::movePlayer(const Input &input)
{
    prevPlayer = player;
    prevTilt = tilt;
    const QVector2D dir(input.right - input.left, input.down - input.up);
    slow = input.slow;
    tilt += (dir.x() - tilt) * 0.18f;
    player += dir.normalized() * (slow ? 2.f : 4.8f);
    player.setX(std::clamp(player.x(), 14.f, Width - 14.f));
    player.setY(std::clamp(player.y(), phase ? 54.f : 24.f, Height - 22.f));
    cooldown = std::max(0, cooldown - 1);
    invincible = std::max(0, invincible - 1);
    flash = std::max(0, flash - 1);

    // 战斗中自动连射。暂停或结算时不推进逻辑，射击冷却也会冻结。
    if (cooldown == 0) {
        for (float offset : {-8.f, 8.f})
            shots.append({player + QVector2D(offset, -8), {0, -13}, Shape::Needle, 6});
        cooldown = ShotInterval;
        sounds << "shot";
    }
    if (input.bomb && bombs > 0 && flash == 0) {
        --bombs;
        flash = 24;
        invincible = std::max(invincible, 84);
        bullets.clear();
        burst(player, 6, 48);
        sounds << "spell";
    }
}

// 普通关按 25、25、30、30 秒分四段。左右成对入场，中段进入不同队形。
void GameEngine::updateEnemies()
{
    const int section = (frame >= 25 * Fps) + (frame >= 50 * Fps) + (frame >= 80 * Fps);
    const int period = section == 0 ? 132 : 210;
    const int wave = frame / period;
    if (frame % period == 1 && frame < StageFrames - 240) {
        auto add = [&](float x, int type) {
            enemies.append({{x, -30}, type, type ? 18 : 10, x});
        };
        constexpr float lanes[] = {270, 123, 382, 206, 430, 162};
        if (section == 0) {
            add(lanes[wave % 6], wave % 2);
        } else {
            const float left = 90 + 40 * (wave % 3);
            add(left, wave % 2);
            add(Width - left, 1 - wave % 2);
            if (section == 1)
                add(270, 0);
        }
    }
    if (section == 3 && frame % 43 == 0)
        BulletPattern::spawn(bullets, Pattern::Rain, {}, player, frame / 43);

    for (auto &enemy : enemies) {
        enemy.prev = enemy.pos;
        const int age = ++enemy.age;
        const int type = enemy.type;
        enemy.pos.setX(enemy.originX + (type ? -1 : 1) * 42 * std::sin(age * 0.022f));
        // 先快速入场，随后减速射击，250 帧后向上退场。
        enemy.pos.setY(-30 + (age < 90 ? age * 2.f : 180 + (age - 90) * 0.48f)
                       - 4.f * std::max(0, age - 250));
        const int t = age - 65;
        if (t < 0 || age > 250)
            continue;
        auto fire = [&](Pattern pattern, int interval) {
            if (t % interval == 0)
                BulletPattern::spawn(bullets, pattern, enemy.pos, player, t / interval);
        };
        switch (section) {
        case 0: fire(type ? Pattern::Aimed : Pattern::Fan, 80); break;
        case 1: fire(type ? Pattern::Ring : Pattern::Fan, 88); break;
        case 2:
            fire(type ? Pattern::Spiral : Pattern::Wave, type ? 14 : 86);
            if (!type)
                fire(Pattern::Cross, 126);
            break;
        case 3: fire(type ? Pattern::Ring : Pattern::Aimed, 105); break;
        }
    }
    enemies.removeIf([](const Enemy &e) { return e.pos.y() < -32; });
}

// 血量过线只进入一次，清掉旧图案，给玩家时间重新站位。
void GameEngine::enterPhase(int next)
{
    phase = next;
    phaseFrame = 0;
    enemies.clear();
    bullets.clear();
    shots.clear();
    burst(boss, 7, 48);
    sounds << "phase";
}

// 三段共享平滑移动轨迹，各自用相对时间编排不同的弹幕组合。
void GameEngine::updateBoss()
{
    const int t = phaseFrame - Intro;
    const int elapsed = frame - StageFrames;
    prevBoss = boss;
    boss = {270 + 104 * std::sin(elapsed * 0.006f), 128 + 18 * std::sin(elapsed * 0.016f)};
    if (t < 0)
        return;
    auto fire = [&](Pattern pattern, int period, int offset = 0) {
        if (t >= offset && (t - offset) % period == 0)
            BulletPattern::spawn(bullets, pattern, boss, player, (t - offset) / period);
    };
    if (phase == 1) {
        fire(Pattern::DoubleSpiral, 10);
        fire(Pattern::Delayed, 210, 68);
    } else if (phase == 2) {
        fire(Pattern::Flower, 74);
        fire(Pattern::Star, 136, 36);
    } else {
        fire(Pattern::Polar, 84);
        fire(Pattern::Delayed, 160, 54);
        fire(Pattern::Spiral, 13);
    }
}

// 每颗自机弹最多命中一个实体。先结算射击，击破阶段后上一波弹幕无效。
void GameEngine::updateShots()
{
    const int threshold = (3 - phase) * (BossLife / 3);
    bool hit = false;
    for (auto &shot : shots) {
        shot.prev = shot.pos;
        shot.pos += shot.vel;
    }
    shots.removeIf([&](const Bullet &shot) {
        if (shot.pos.y() < -24)
            return true;
        for (auto &enemy : enemies) {
            if (enemy.hp > 0 && touches(shot.pos, enemy.pos, EnemyRadius + shot.radius)) {
                if (--enemy.hp == 0) {
                    score += enemy.type ? 1600 : 1000;
                    ++kills;
                    burst(enemy.pos, enemy.type ? 6 : 5, 20);
                    sounds << "kill";
                }
                burst(shot.pos, 7, 2);
                hit = true;
                return true;
            }
        }
        // 同帧数颗自机弹重合时，血量也只能扣到当前阶段的下限。
        if (phase && phaseFrame >= Intro && bossHp > threshold
            && touches(shot.pos, boss, BossRadius + shot.radius)) {
            --bossHp;
            burst(shot.pos, 6, 2);
            hit = true;
            score += 10;
            return true;
        }
        return false;
    });
    if (hit)
        sounds << "hit";
    enemies.removeIf([](const Enemy &e) { return e.hp <= 0; });
    if (phase && bossHp == threshold) {
        score += 10000;
        if (bossHp > 0) {
            enterPhase(phase + 1);
        } else {
            cleared = finished = true;
            ++kills;
            bullets.clear();
            burst(boss, 4, 64);
            sounds << "clear";
        }
    }
}

// 先更新弹道，再用内外两圈区分受击和擦弹。命中后整屏最多扣一命。
void GameEngine::updateBullets()
{
    bool hurt = phase && phaseFrame >= Intro && touches(boss, player, BossRadius + HitRadius);
    for (const auto &enemy : enemies)
        hurt |= touches(enemy.pos, player, EnemyRadius + HitRadius);
    const int previous = graze;
    for (auto &b : bullets) {
        b.prev = b.pos;
        ++b.age;
        if (b.motion == Motion::Delayed && b.age <= Delay)
            continue;
        b.pos += b.vel;
        if (b.motion == Motion::Wave)
            b.pos.setX(b.pos.x() + 1.2f * std::cos(b.age * 0.08f));
        if (invincible)
            continue;
        const float reach = b.radius + HitRadius;
        if (touches(b.pos, player, reach)) {
            hurt = true;
        } else if (!b.grazed && touches(b.pos, player, reach + 13)) {
            b.grazed = true;
            ++graze;
            score += 50;
            burst(b.pos, 7, 3);
        }
    }
    if (previous != graze)
        sounds << "graze";
    if (hurt && !invincible) {
        finished = --lives == 0;
        invincible = 150;
        bullets.clear();
        burst(player, 0, 32);
        sounds << "hurt";
    }
    bullets.removeIf([](const Bullet &b) {
        return b.age > 600 || b.pos.x() < -32 || b.pos.x() > Width + 32
            || b.pos.y() < -32 || b.pos.y() > Height + 32;
    });
}

// 不使用随机源，重放同一组输入时粒子轨迹一致。
void GameEngine::burst(QVector2D pos, int color, int count)
{
    for (int i = 0; i < count && particles.size() < 180; ++i) {
        const float a = i * 2.4f + frame * 0.1f;
        const QVector2D dir(std::cos(a), std::sin(a));
        particles.append({pos, (1 + i % 5) * dir, color, 24, pos});
    }
}
