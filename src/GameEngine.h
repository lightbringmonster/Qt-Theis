#pragma once

#include "GameEntities.h"
#include <QStringList>
#include <QVector>

// 单局规则。窗口每 1/60 秒提交一次输入，绘制时只读这些数据。
class GameEngine {
public:
    static constexpr int Width = 540, Height = 720, Fps = 60;
    static constexpr int StageFrames = 110 * Fps, BossLife = 2160;
    static constexpr int Intro = 90, Delay = 45;  // 阶段切入与预警弹的安全帧数
    static constexpr float HitRadius = 6; // 自机受击半径，与低速时的红点一致
    static constexpr int ShotInterval = 5; // 每 5 个逻辑步自动齐射一次

    int frame = 0, score = 0, lives = 3, bombs = 3, kills = 0, graze = 0;
    bool finished = false, cleared = false, slow = false;
    QVector2D player{270, 620}, boss{270, 128};
    float tilt = 0;
    int invincible = 0, flash = 0;  // 剩余帧数，闪光最长 24 帧
    int phase = 0, phaseFrame = 0, bossHp = BossLife;
    QVector<Enemy> enemies;
    QVector<Bullet> bullets, shots;
    QVector<Particle> particles;
    QStringList sounds;

    void reset();
    void step(const Input &input);

private:
    int cooldown = 0;
    void movePlayer(const Input &input);
    void updateEnemies();
    void enterPhase(int next);
    void updateBoss();
    void updateShots();
    void updateBullets();
    void burst(QVector2D pos, int color, int count);
};
