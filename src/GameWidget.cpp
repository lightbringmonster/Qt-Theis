#include "GameWidget.h"
#include "Artwork.h"

#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>

namespace {
constexpr double Pi = 3.141592653589793;
const QColor gold("#f4d699"), ivory("#fff5e5"), blue("#afefff");
const QColor colors[] = {"#ff214f", "#3676ff", "#b35aff", "#2ceaa1",
                         "#ffbd28", "#ff58ad", "#19dffb", "#bfcfff"};
const QString spells[] = {"", "星符「双弦天河」", "花符「乱樱星雨」", "月符「镜湖轮回」"};

// 用像素作字号，和场景一起缩放。字距以逻辑像素为单位。
QFont fontFor(const QString &family, int size, double spacing = 0)
{
    QFont f(family);
    f.setPixelSize(size);
    f.setLetterSpacing(QFont::AbsoluteSpacing, spacing);
    return f;
}

// 从中心定位贴图。局部旋转随 restore 一起撤销，不影响下一颗子弹。
void sprite(QPainter &p, const QPixmap &image, QPointF center, double size, double angle = 0)
{
    p.save();
    p.translate(center);
    if (angle != 0) p.rotate(angle);
    p.drawPixmap(QRectF(-size/2, -size/2, size, size), image, image.rect());
    p.restore();
}

// 内外半径交替取点。四角星用于装饰，五角星用于弹幕。
QPainterPath star(int points, double outer, double inner)
{
    QPainterPath path;
    path.moveTo(0, -outer);
    for (int i = 1; i < 2 * points; ++i) {
        const double r = i % 2 ? inner : outer;
        path.lineTo(r * std::sin(Pi*i/points), -r * std::cos(Pi*i/points));
    }
    path.closeSubpath();
    return path;
}

// 只在构造时为每个形色组合绘一次渐变。白芯提示危险区，柔光不参与碰撞。
QPixmap bulletImage(Shape shape, QColor color)
{
    QPainterPath path;
    switch (shape) {
    case Shape::Orb: path.addEllipse(QPointF(), 6.2, 6.2); break;
    case Shape::Rice: path.addEllipse(QPointF(), 4.1, 8); break;
    case Shape::Diamond: path.addPolygon({{0,-9}, {6,0}, {0,9}, {-6,0}, {0,-9}}); break;
    case Shape::Star: path = star(5, 10, 5.4); break;
    case Shape::Petal:
        path.moveTo(0,-7);
        path.cubicTo(-7,-13, -8,1, 0,9);
        path.cubicTo(8,1, 7,-13, 0,-7);
        break;
    case Shape::Jade: path.addEllipse(QPointF(), 12, 12); break;
    case Shape::Butterfly:
        for (int s : {-1,1}) {
            path.moveTo(0,0);
            path.cubicTo(s*13,-17, s*13,-1, s*6,1);
            path.cubicTo(s*12,9, s*2,10, 0,0);
        }
        path.setFillRule(Qt::WindingFill);
        break;
    case Shape::Needle: path.addPolygon({{0,-13}, {3,-1}, {0,10}, {-3,-1}, {0,-13}}); break;
    case Shape::Halo: path.addEllipse(QPointF(), 9, 9); break;
    case Shape::Count: return {};
    }
    QPixmap pix(72,72);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(36,36);
    p.scale(2,2);
    QRadialGradient glow(0,0,18);
    glow.setColorAt(0, QColor(color.red(),color.green(),color.blue(),194));
    glow.setColorAt(1, Qt::transparent);
    p.fillRect(QRectF(-18,-18,36,36), glow);
    QRadialGradient body(0,0,0.5);
    body.setCoordinateMode(QGradient::ObjectBoundingMode);
    body.setCenter(0.5,0.5);
    body.setFocalPoint(0.46,0.43);
    body.setColorAt(0.34, Qt::white);
    body.setColorAt(0.72, color);
    body.setColorAt(1, color.darker(158));
    if (shape == Shape::Halo) {
        body.setColorAt(0.35, color.darker(210));
        body.setColorAt(0.68, Qt::white);
    }
    p.setPen(QPen(QColor(17,7,46,200), 2.6));
    p.drawPath(path);
    p.setPen(QPen(color.lighter(165), 0.95));
    p.setBrush(body);
    p.drawPath(path);
    if (shape == Shape::Butterfly) {
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        p.drawEllipse(QPointF(), 2, 5);
    }
    return pix;
}

// 自机发射朱印符札，避免与雨幕中的冰蓝针弹混淆。
QPixmap playerShot()
{
    QPixmap image(72,72);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(36,36);
    p.scale(2,2);
    QLinearGradient trail(0,1,0,18);
    trail.setColorAt(0,gold);
    trail.setColorAt(1,Qt::transparent);
    p.fillRect(QRectF(-3.5,1,7,17),trail);
    p.setPen(QPen(QColor("#c74844"),0.8));
    p.setBrush(ivory);
    p.drawRect(QRectF(-3.5,-9,7,15));
    p.fillPath(star(4,3,1.4).translated(0,-4),QColor("#c74844"));
    p.drawLine(0,0,0,4);
    return image;
}

// 缓存月轮纹样，运行时只改变位置、角度与大小。
QPixmap magicSeal()
{
    QPixmap result(512,512);
    result.fill(Qt::transparent);
    QPainter p(&result);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(256,256);
    p.setPen(QPen(gold, 2));
    for (int r : {153,200,210,235}) p.drawEllipse(QPointF(),r,r);
    for (int i = 0; i < 72; ++i) {
        if (i % 6 == 0) {
            p.drawLine(0,-198,172,99);
            p.fillPath(star(4,13,4).translated(0,-235), ivory);
        }
        p.drawLine(0,-217,0,-226);
        p.rotate(5);
    }
    return result;
}

// 首领的绯色结界只作衬景。内侧五芒与同心圆缓存为一张透明纹理。
QPixmap bossAura()
{
    QPixmap image(640,640);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(320,320);
    QRadialGradient halo(0,0,320);
    halo.setColorAt(0,QColor(255,85,149,28));
    halo.setColorAt(0.78,QColor(244,54,111,10));
    halo.setColorAt(0.885,QColor(247,44,85,180));
    halo.setColorAt(0.904,QColor(255,201,217,220));
    halo.setColorAt(0.93,QColor(255,49,83,140));
    halo.setColorAt(1,Qt::transparent);
    p.fillRect(-320,-320,640,640,halo);
    QPainterPath lines;
    for (int i=0; i<5; ++i) {
        const double a = 4*Pi*i/5;
        const QPointF point(283*std::sin(a),-283*std::cos(a));
        if (i == 0) lines.moveTo(point);
        else lines.lineTo(point);
    }
    lines.closeSubpath();
    for (int r : {276,304}) lines.addEllipse(QPointF(),r,r);
    p.strokePath(lines,QPen(QColor(255,83,113,102),12));
    p.strokePath(lines,QPen(QColor(255,202,215,230),3.5));
    for (int i=0; i<60; ++i) {
        p.setPen(QPen(QColor(255,230,234,180),2));
        p.drawLine(0,-284,0,-297);
        if (i%12 == 0) p.fillPath(star(4,16,5).translated(0,-283),ivory);
        p.rotate(6);
    }
    return image;
}

// 末段的透明度逐渐降低，循环时从相邻像素过渡到竹林上端。
QPixmap loopTexture(const QPixmap &source)
{
    QPixmap tile = source.scaled(1080,1680,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
    QPixmap tail(1080,240);
    tail.fill(Qt::transparent);
    QPainter fade(&tail);
    fade.drawPixmap(0,0,tile,0,1440,1080,240);
    QLinearGradient mask(0,0,0,240);
    mask.setColorAt(0,Qt::black);
    mask.setColorAt(1,Qt::transparent);
    fade.setCompositionMode(QPainter::CompositionMode_DestinationIn);
    fade.fillRect(tail.rect(),mask);
    fade.end();
    QPainter merge(&tile);
    merge.drawPixmap(0,0,tail);
    merge.end();
    return tile.copy(0,0,1080,1440);
}

// 花纹、细线与固定字样只绘制一次，避免每帧重新计算中文路径。
QPixmap makeBackdrop()
{
    const QRect canvas(QPoint(),Artwork::Canvas);
    QPixmap image(Artwork::Canvas*2);
    image.fill(QColor("#5e5077"));
    QPainter p(&image);
    p.scale(2,2);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const QPixmap flowers(":/assets/backgrounds/brocade.jpg");
    const QSize crop = canvas.size().scaled(flowers.size(),Qt::KeepAspectRatio);
    p.drawPixmap(canvas,flowers,QRect(0,(flowers.height()-crop.height())/2,crop.width(),crop.height()));
    QLinearGradient silk(0,0,0,756);
    silk.setColorAt(0,QColor(20,13,52,130));
    silk.setColorAt(0.5,QColor(48,23,58,96));
    silk.setColorAt(1,QColor(28,17,58,138));
    p.fillRect(canvas,silk);
    for (int d=12; d>0; --d)
        p.fillRect(Artwork::Field.adjusted(-d,-d,d,d),QColor(13,8,22,36-2*d));
    p.setPen(QPen(QColor("#201927"),2));
    p.drawRect(Artwork::Field.adjusted(-1,-1,1,1));

    // 上段为关卡与分数，中段为库存，下段为对局统计和作品名。
    auto label = [&](int y, const QString &word, QColor color) {
        QFont f = fontFor("Microsoft YaHei",21,1);
        f.setBold(true);
        Artwork::outlined(p,word,f,{619.0,double(y)},color,3.4,Qt::AlignLeft);
        QLinearGradient line(611,0,977,0);
        line.setColorAt(0,Qt::transparent);
        line.setColorAt(0.12,color);
        line.setColorAt(0.86,color);
        line.setColorAt(1,Qt::transparent);
        p.fillRect(611,y+20,366,2,line);
    };
    Artwork::outlined(p,"Stage 01",Artwork::display(25),{723,40},ivory,3.6);
    auto brush = fontFor("Ma Shan Zheng",31,2);
    brush.setFamilies({"Ma Shan Zheng","KaiTi"});
    Artwork::outlined(p,"镜湖参道",brush,{862,40},ivory,3.4);
    label(89,"最高分","#ffcedb");
    label(132,"得分","#fff8e8");
    label(193,"剩余生命","#ffa2ce");
    label(254,"符卡","#acfbd1");
    label(364,"击破","#ffcd86");
    label(408,"擦弹","#88edff");
    label(452,"时间","#f6edff");

    brush.setPixelSize(80);
    brush.setLetterSpacing(QFont::AbsoluteSpacing,7);
    Artwork::outlined(p,"幻月谭",brush,{795,592},QColor("#fff9fb"),3.7);
    Artwork::outlined(p,"Lunar Phantasm",Artwork::display(25),{795,654},ivory,3.2);
    return image;
}
} // namespace

// 资源从 qrc 提前加载，绘制路径中没有文件读写。
GameWidget::GameWidget(QWidget *parent) : QWidget(parent)
{
    setAttribute(Qt::WA_OpaquePaintEvent);
    backdrop = makeBackdrop();
    scenery = loopTexture(QPixmap(":/assets/backgrounds/stage.jpg"));
    auto character = [](const QString &name, int size) {
        return QPixmap(":/assets/characters/"+name+".png").scaledToWidth(size,Qt::SmoothTransformation);
    };
    player = character("player",116);
    enemies[0] = character("fairy",100);
    enemies[1] = character("spirit",116);
    guardian = character("guardian",220);
    portrait.load(":/assets/characters/boss.png");
    seal = magicSeal();
    aura = bossAura();
    talisman = playerShot();
    for (int i = 0; i < static_cast<int>(Shape::Count); ++i)
        for (int j = 0; j < 8; ++j)
            ammo[i][j] = bulletImage(static_cast<Shape>(i), colors[j]);
}

// 按照与菜单相同的比例居中绘制，在战场内部继续使用原来的坐标和碰撞半径。
void GameWidget::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(),QColor("#0c0912"));
    p.setTransform(Artwork::fit(size()));
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    p.setClipRect(QRect(QPoint(),Artwork::Canvas));
    drawHud(p);
    p.translate(Artwork::Field.topLeft());
    p.setClipRect(0,0,GameEngine::Width,GameEngine::Height);
    drawField(p);
}

// 右栏只使用本局已有的数据，心和星各对应一份真实库存。
void GameWidget::drawHud(QPainter &p) const
{
    p.save();
    p.setClipRegion(QRegion(QRect(QPoint(),Artwork::Canvas)) - QRegion(Artwork::Field));
    p.drawPixmap(QRect(QPoint(),Artwork::Canvas),backdrop,backdrop.rect());
    auto value = [&](int y,const QString &text,QColor tint,int size) {
        QFont f = fontFor("Cambria",size);
        f.setBold(true);
        Artwork::outlined(p,text,f,{963.0,double(y)},tint,3.6,Qt::AlignRight);
    };
    value(89,QString::number(highScore),"#f4d8df",29);
    value(132,QString::number(engine.score),Qt::white,34);
    value(364,QString::number(engine.kills),"#ffbf71",27);
    value(408,QString::number(engine.graze),"#78effc",27);
    const int seconds = engine.frame / GameEngine::Fps;
    value(452,QString::asprintf("%02d:%02d",seconds/60,seconds%60),ivory,27);

    QPainterPath heart;
    heart.moveTo(0,12);
    heart.cubicTo(-28,-6,-8,-20,0,-8);
    heart.cubicTo(8,-20,28,-6,0,12);
    heart.closeSubpath();
    const auto spell = star(5,14,7);
    for (int i=0; i<3; ++i) {
        const int x=864+i*42;
        p.setPen(QPen(QColor("#321531"),2.5,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        p.setBrush(i<engine.lives ? QColor("#ffdfef") : QColor(60,26,53,150));
        p.drawPath(heart.translated(x,193));
        p.setPen(QPen(QColor("#042f2b"),2.5,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        p.setBrush(i<engine.bombs ? QColor("#b0ffce") : QColor(14,62,52,168));
        p.drawPath(spell.translated(x,254));
    }
    if (showFps) value(732,QString("%1 FPS").arg(fps),ivory,17);
    if (engine.phase) {
        // 底边标记跟随首领的横坐标，只提供瞄准提示。
        const QPointF mark(Artwork::Field.left()+engine.boss.x(),746);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(148,24,62,225));
        p.drawRoundedRect(QRectF(mark.x()-36,738,72,17),6,6);
        p.setFont(fontFor("Georgia",13,0.7));
        p.setPen(ivory);
        p.drawText(QRectF(mark.x()-36,737,72,18),Qt::AlignCenter,"Enemy");
    }
    p.restore();
}

// 在敌弹下方画玩家与粒子，最后补判定点，保证被围住时仍能看清。
void GameWidget::drawField(QPainter &p)
{
    const auto &g = engine;
    const int offset = (g.frame/2) % GameEngine::Height;
    for (int y : {offset-GameEngine::Height,offset})
        p.drawPixmap(QRect(0,y,540,720),scenery,scenery.rect());
    const QColor tint[] = {{7,14,24,26},{4,25,49,65},{57,9,48,68},{31,11,53,79}};
    p.fillRect(0,0,540,720,tint[g.phase]);
    // 上方雾色、下方暗部固定在视口，滚动时自机周围始终有足够对比度。
    QLinearGradient mist(0,0,0,720);
    mist.setColorAt(0,QColor(218,210,224,45));
    mist.setColorAt(0.44,Qt::transparent);
    mist.setColorAt(1,QColor(0,6,16,88));
    p.fillRect(0,0,540,720,mist);
    for (int i = 0; i < 28; ++i) {
        const double x = 26 + i*151 % 484 + 22*std::sin(g.frame*0.018+i);
        const double y = std::fmod(g.frame*(0.48+0.14*(i%4))+i*67,744.0)-12;
        p.fillPath(star(4,1.5+i%3,0.7).translated(x,y), QColor(193,248,165,117));
    }
    p.setOpacity(0.79);
    for (const auto &s : g.shots)
        sprite(p,talisman,s.pos.toPointF(),36);
    p.setOpacity(1);
    if (g.phase) {
        p.setOpacity(0.71);
        sprite(p,aura,g.boss.toPointF(),326+5*std::sin(g.frame*0.035),g.frame*0.23);
        p.setOpacity(1);
    }
    const auto playerPos = g.player.toPointF();
    if (g.flash) {
        p.setOpacity(g.flash/24.0);
        sprite(p,seal,playerPos,90+(24-g.flash)*40,g.frame*3);
        p.fillRect(0,0,540,720,QColor(204,239,255,103));
    }
    if (g.slow) {
        p.setOpacity(0.76);
        sprite(p,seal,playerPos,68,g.frame*1.8);
    }
    p.setOpacity(g.invincible && g.invincible%10 < 5 ? 0.42 : 1);
    sprite(p,player,playerPos,58,12*g.tilt);
    p.setOpacity(1);
    for (const auto &v : g.particles) {
        QColor c = colors[v.color];
        c.setAlphaF(v.life/24.0);
        p.fillPath(star(4,2+v.life*0.25,1.6).translated(v.pos.toPointF()),c);
    }
    drawBullets(p);
    // 敌人覆盖刚生成的密集弹群，玩家接近时改为半透明，以免遮住近身威胁。
    for (const auto &e : g.enemies) {
        p.setOpacity(std::clamp((e.pos-g.player).length()/96.0,0.36,1.0));
        sprite(p,enemies[e.type],e.pos.toPointF(),e.type ? 58 : 50,6*std::sin(e.age*0.07));
    }
    p.setOpacity(1);
    if (g.phase) drawBoss(p);
    if (g.slow) {
        p.setPen(QPen(QColor("#241134"),2));
        p.setBrush(Qt::white);
        constexpr auto outline = GameEngine::HitRadius + 3;
        p.drawEllipse(playerPos,outline,outline);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#ed0042"));
        p.drawEllipse(playerPos,GameEngine::HitRadius,GameEngine::HitRadius);
    }
}

// 按实际像素大小、每 15 度缓存一张旋转图，避免对上千颗弹重复插值。
void GameWidget::drawBullets(QPainter &p)
{
    const double zoom = p.deviceTransform().m11();
    const int side = std::max(1,qRound(36*zoom));
    if (side != bulletPixels) {
        rotations.clear();
        bulletPixels = side;
    }
    p.save();
    p.scale(1/zoom,1/zoom);
    for (const auto &b : engine.bullets) {
        const QPointF center = b.pos.toPointF()*zoom;
        if (b.motion == Motion::Delayed && b.age <= GameEngine::Delay) {
            // 停留期只画预警圈，收拢到实弹大小时再显现弹芯。
            const double r = zoom*(14 - 5.0*b.age/GameEngine::Delay);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(colors[b.color],1.3*zoom));
            p.drawEllipse(center,r,r);
            continue;
        }
        double angle = 0;
        if (b.shape == Shape::Star)
            angle = b.age * 2.2;
        else if (b.shape != Shape::Orb && b.shape != Shape::Jade && b.shape != Shape::Halo)
            angle = std::atan2(b.vel.y(),b.vel.x()) * 180 / Pi - 90;
        const int shape = static_cast<int>(b.shape);
        const int bin = (qRound(angle/15)+24)%24;
        auto &pix = rotations[(shape*8+b.color)*24+bin];
        if (pix.isNull()) {
            pix = QPixmap(side,side);
            pix.fill(Qt::transparent);
            QPainter cache(&pix);
            cache.setRenderHint(QPainter::SmoothPixmapTransform);
            sprite(cache,ammo[shape][b.color],{side*0.5,side*0.5},side,bin*15);
        }
        p.drawPixmap((center-QPointF(side*0.5,side*0.5)).toPoint(),pix);
    }
    p.restore();
}

// 三段共用总血条。切换时利用无弹间隔展现立绘，不额外开启动画计时器。
void GameWidget::drawBoss(QPainter &p) const
{
    const auto &g = engine;
    const QColor accent[] = {ivory,blue,QColor("#ffaade"),gold};
    const auto color = accent[g.phase];
    const auto pos = g.boss.toPointF();
    p.save();
    const double t = double(g.phaseFrame) / GameEngine::Intro;
    const double cutIn = std::clamp(std::min(t*7,(1-t)*6),0.0,1.0);
    p.setOpacity((1-cutIn)*std::clamp((g.boss-g.player).length()/122.0,0.36,1.0));
    sprite(p,guardian,pos,110,-6*std::sin(g.frame*0.045));
    p.setOpacity(std::clamp((g.player.y()-32)/64.0,0.15,1.0));
    p.fillRect(0,0,540,40,QColor(8,6,24,219));
    p.setPen(color);
    p.setFont(fontFor("KaiTi",18));
    p.drawText(14,23,"月咏 · 朔夜");
    p.drawText(QRect(150,1,379,30),Qt::AlignRight|Qt::AlignVCenter,spells[g.phase]);
    p.fillRect(14,31,512,4,QColor("#514960"));
    p.fillRect(14,31,512*g.bossHp/GameEngine::BossLife,4,color);
    for (int x : {185,355}) p.fillPath(star(4,6,3).translated(x,33),ivory);

    if (cutIn > 0) {
        p.setOpacity(cutIn);
        const double w = 455.0*portrait.width()/std::max(1,portrait.height());
        const double x = 367 - 72*t + 160*std::pow(1-t,6);
        p.drawPixmap(QRectF(x-w/2,85,w,455),portrait,portrait.rect());
        QLinearGradient band(0,0,470,0);
        band.setColorAt(0,QColor(11,7,41,234));
        band.setColorAt(1,Qt::transparent);
        p.fillRect(0,366,470,99,band);
        p.setFont(fontFor("Georgia",15,3));
        p.drawText(31,398,QString("SPELL CARD   0%1").arg(g.phase));
        p.setPen(ivory);
        p.setFont(fontFor("KaiTi",33));
        p.drawText(28,441,spells[g.phase]);
    }
    p.restore();
}