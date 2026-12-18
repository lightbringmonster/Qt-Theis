#pragma once

#include "GameEngine.h"
#include <QHash>
#include <QPixmap>
#include <QWidget>

// 战斗视图。MainWindow 推进 engine，这里只读取当前帧并绘制。
class GameWidget : public QWidget {
public:
    explicit GameWidget(QWidget *parent = nullptr);
    GameEngine engine;
    int highScore = 0, fps = 0;
    bool showFps = false;

protected:
    void paintEvent(QPaintEvent *) override;

private:
    QPixmap backdrop, scenery, player, enemies[2], guardian, portrait, seal, aura, talisman;
    QPixmap ammo[static_cast<int>(Shape::Count)][8];
    QHash<int,QPixmap> rotations;
    int bulletPixels = 0;
    void drawHud(QPainter &p) const;
    void drawField(QPainter &p);
    void drawBoss(QPainter &p) const;
    void drawBullets(QPainter &p);
};
