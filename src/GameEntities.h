#pragma once

#include <QVector2D>

// 一帧的按键快照。只有符卡是按下沿触发，其他动作可以长按。
struct Input {
    bool left = false, right = false, up = false, down = false;
    bool slow = false, bomb = false;
};

enum class Shape { Orb, Rice, Diamond, Star, Petal, Jade, Butterfly, Needle, Halo, Count };
enum class Motion { Straight, Wave, Delayed };

// 敌弹与自机弹共用数据。颜色依次为红、蓝、紫、绿、金、粉、青、银。
// prev 在末尾存放上一步位置，供绘制层在逻辑帧之间插值，聚合初始化可以省略。
struct Bullet {
    QVector2D pos, vel;
    Shape shape = Shape::Orb;
    int color = 0;
    float radius = 4;
    Motion motion = Motion::Straight;
    int age = 0;
    bool grazed = false;
    QVector2D prev;
};

// type 0、1 对应两种敌人。出生横坐标用于计算左右摆动。
struct Enemy {
    QVector2D pos;
    int type, hp;
    float originX;
    int age = 0;
    QVector2D prev;
};

// 只在逻辑步内移动和衰减，暂停之后特效也会一起冻结。
struct Particle {
    QVector2D pos, vel;
    int color, life;
    QVector2D prev;
};
