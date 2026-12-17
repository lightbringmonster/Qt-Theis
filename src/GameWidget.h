#pragma once

#include "GameEngine.h"
#include <QHash>
#include <QPixmap>
#include <QWidget>

// 战斗视图。MainWindow 推进 engine，这里按帧间比例插值并绘制。
class GameWidget : public QWidget {
public:
    explicit GameWidget(QWidget *parent = nullptr);
    GameEngine engine;
    float alpha = 1;  // 距下一步逻辑帧的进度 0-1，绘制位置按 prev+alpha 插值
    int highScore = 0, fps = 0;
    bool showFps = false;
    // 联机对局时由 MainWindow 每帧刷新；-1 表示尚无往返时延样本。
    int onlineRtt = -1;
    int onlineDelay = 0;

protected:
    void paintEvent(QPaintEvent *) override;

private:
    // 设备分辨率下缓存的文本与旋转贴图，窗口缩放后整体重建。
    struct Glyph { QPixmap pix; QPointF anchor; QString text; };
    QPixmap backdrop, scenery, player, allyPlane, enemies[2], guardian, portrait, seal, aura,
            talisman, allyTalisman, dust[3];
    QPixmap ammo[static_cast<int>(Shape::Count)][8];
    QPixmap hudBase, sceneryView, overlays[4], portraitView;
    int hudLives = -1, hudBombs = -1;
    QHash<int,QPixmap> rotations;
    QHash<qint64,QPixmap> sprites;
    QHash<QString,Glyph> glyphs;
    int bulletPixels = 0;
    double view = 0;
    void drawHud(QPainter &p);
    void drawField(QPainter &p);
    void drawBoss(QPainter &p);
    void drawBullets(QPainter &p);
    // 把 source 按设备分辨率和角度分箱缓存后直绘，逻辑坐标经缩放映射到设备。
    void blit(QPainter &p, qint64 key, const QPixmap &source, QPointF center,
              double size, double angle = 0, int binDegrees = 5);
};
