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
    // 模式与友机参数属于本局配置，不能随局面一起被默认值覆盖。
    const GameMode previousMode = mode;
    const AllySettings settings = allySettings;
    *this = GameEngine{};
    mode = previousMode;
    allySettings.durability = std::clamp(settings.durability, 1, 9);
    allySettings.respawnFrames = std::clamp(settings.respawnFrames, 1, 10 * Fps);
    if (mode != GameMode::Single) {
        ally.active = true;
        ally.durability = allySettings.durability;
        ally.pos = {std::clamp(player.x() - 56.f, 14.f, Width - 14.f),
                    std::clamp(player.y() + 52.f, phase ? 54.f : 24.f, Height - 36.f)};
        ally.prev = ally.pos;
    }
}

// 每次只走一帧，不读取系统时间。暂停时由窗口停止调用。
void GameEngine::step(const Input &input)
{
    step(input, {});
}

void GameEngine::step(const Input &input, const Input &allyInput)
{
    sounds.clear();
    if (finished)
        return;
    ++frame;
    ++phaseFrame;
    if (allyLineFrames > 0)
        --allyLineFrames;
    for (auto &p : particles) {
        p.prev = p.pos;
        p.pos += p.vel;
        --p.life;
    }
    particles.removeIf([](const Particle &p) { return p.life <= 0; });

    movePlayer(input);
    if (mode != GameMode::Single)
        moveAlly(allyInput);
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

// FNV-1a 64 位校验。联机两端逐帧输入一致时，这个值也应一致。
quint64 GameEngine::stateChecksum() const
{
    quint64 hash = 1469598103934665603ULL;
    auto add = [&hash](const void *data, size_t size) {
        const auto *bytes = static_cast<const unsigned char *>(data);
        for (size_t i = 0; i < size; ++i) {
            hash ^= bytes[i];
            hash *= 1099511628211ULL;
        }
    };
    auto addInt = [&add](int value) { add(&value, sizeof(value)); };
    auto addFloat = [&add](float value) { add(&value, sizeof(value)); };
    auto addBool = [&add](bool value) { const unsigned char byte = value; add(&byte, 1); };
    auto addVec = [&addFloat](QVector2D value) { addFloat(value.x()); addFloat(value.y()); };

    addInt(frame); addInt(score); addInt(lives); addInt(bombs); addInt(kills); addInt(graze);
    addBool(finished); addBool(cleared); addBool(slow);
    addInt(phase); addInt(phaseFrame); addInt(bossHp);
    addInt(invincible); addInt(flash); addInt(cooldown);
    addInt(int(mode));
    addInt(allySettings.durability); addInt(allySettings.respawnFrames);
    addVec(player); addVec(boss); addFloat(tilt);
    addVec(ally.pos); addInt(ally.durability); addInt(ally.cooldown);
    addInt(ally.invincible); addInt(ally.respawn); addFloat(ally.tilt); addBool(ally.active);
    addInt(int(enemies.size()));
    for (const auto &enemy : enemies) {
        addVec(enemy.pos); addInt(enemy.type); addInt(enemy.hp);
        addFloat(enemy.originX); addInt(enemy.age);
    }
    addInt(int(bullets.size()));
    for (const auto &bullet : bullets) {
        addVec(bullet.pos); addVec(bullet.vel); addInt(int(bullet.shape));
        addInt(bullet.color); addFloat(bullet.radius); addInt(int(bullet.motion));
        addInt(bullet.age); addBool(bullet.grazed); addBool(bullet.ally);
    }
    addInt(int(shots.size()));
    for (const auto &shot : shots) {
        addVec(shot.pos); addVec(shot.vel); addInt(int(shot.shape));
        addInt(shot.color); addFloat(shot.radius); addInt(int(shot.motion));
        addInt(shot.age); addBool(shot.grazed); addBool(shot.ally);
    }
    return hash;
}

// 友机同样只接受按键快照，因此飞控逻辑、加速减速和判定都能被重放与测试。
void GameEngine::moveAlly(const Input &input)
{
    AllyState &a = ally;
    if (!a.active) {
        if (a.respawn > 0 && --a.respawn == 0) {
            a.active = true;
            a.durability = allySettings.durability;
            a.invincible = 120;
            a.cooldown = 0;
            a.tilt = 0;
            a.pos = {std::clamp(player.x() - 56.f, 14.f, Width - 14.f),
                     std::clamp(player.y() + 52.f, phase ? 54.f : 24.f, Height - 36.f)};
            // 复活是瞬移，插值起点跟随新位置，避免拖出残影。
            a.prev = a.pos;
            burst(a.pos, 1, 24);
        }
        return;
    }
    a.prev = a.pos;
    a.prevTilt = a.tilt;
    const QVector2D dir(input.right - input.left, input.down - input.up);
    a.tilt += (dir.x() - a.tilt) * 0.18f;
    a.pos += dir.normalized() * (input.slow ? 2.f : 4.8f);
    a.pos.setX(std::clamp(a.pos.x(), 14.f, Width - 14.f));
    a.pos.setY(std::clamp(a.pos.y(), phase ? 54.f : 24.f, Height - 22.f));
    a.cooldown = std::max(0, a.cooldown - 1);
    a.invincible = std::max(0, a.invincible - 1);
    if (a.cooldown == 0) {
        for (float offset : {-8.f, 8.f}) {
            Bullet shot;
            shot.pos = a.pos + QVector2D(offset, -8);
            shot.vel = {0, -13};
            shot.shape = Shape::Needle;
            shot.color = 1;
            shot.ally = true;
            shots.append(shot);
        }
        a.cooldown = AllyShotInterval;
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
    bool allyHurt = false;
    if (mode != GameMode::Single && ally.active) {
        allyHurt = phase && phaseFrame >= Intro && touches(boss, ally.pos, BossRadius + HitRadius);
        for (const auto &enemy : enemies)
            allyHurt |= touches(enemy.pos, ally.pos, EnemyRadius + HitRadius);
    }
    const int previous = graze;
    for (auto &b : bullets) {
        b.prev = b.pos;
        ++b.age;
        if (b.motion == Motion::Delayed && b.age <= Delay)
            continue;
        b.pos += b.vel;
        if (b.motion == Motion::Wave)
            b.pos.setX(b.pos.x() + 1.2f * std::cos(b.age * 0.08f));
        const float reach = b.radius + HitRadius;
        if (!invincible) {
            if (touches(b.pos, player, reach)) {
                hurt = true;
            } else if (!b.grazed && touches(b.pos, player, reach + 13)) {
                b.grazed = true;
                ++graze;
                score += 50;
                burst(b.pos, 7, 3);
            }
        }
        if (ally.active && !ally.invincible && touches(b.pos, ally.pos, reach))
            allyHurt = true;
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
    if (allyHurt && ally.active && !ally.invincible) {
        --ally.durability;
        ally.invincible = 90;
        burst(ally.pos, 1, 24);
        if (!sounds.contains("hurt"))
            sounds << "hurt";
        if (ally.durability <= 0) {
            ally.durability = 0;
            ally.active = false;
            ally.respawn = allySettings.respawnFrames;
        }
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
