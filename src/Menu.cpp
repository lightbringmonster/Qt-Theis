#include "MainWindow.h"
#include "Artwork.h"
#include <QHeaderView>
#include <QPainter>
#include <QPainterPath>
#include <QSlider>
#include <QTableView>
#include <cmath>

namespace {
const QColor ivory("#fff6e8"), gold("#ffdc9c"), mist("#cdd6f5"), pink("#ffa3b7");
const QString cn = "Microsoft YaHei";
const QString roman = "Georgia";

QString durationText(int seconds)
{
    return QString::asprintf("%02d:%02d", seconds / 60, seconds % 60);
}

// 中英文分别选字族。字体像素随画布缩放，避免系统 DPI 改变排版。
QFont face(const QString &family, int size, double spacing = 0)
{
    QFont font;
    font.setFamilies({family, "KaiTi", cn});
    font.setPixelSize(size);
    font.setLetterSpacing(QFont::AbsoluteSpacing, spacing);
    return font;
}

// 月牙形光标和四角星都由路径绘制，随高亮文字一起平移。
void crescent(QPainter &p, QPointF center)
{
    QPainterPath disc, cut;
    disc.addEllipse(center, 12, 12);
    cut.addEllipse(center + QPointF(5, -4), 11, 11);
    p.fillPath(disc.subtracted(cut), gold);
    p.setPen(QPen(ivory, 1.5));
    p.drawLine(center + QPointF(4,-5),center + QPointF(4,5));
    p.drawLine(center,center + QPointF(8,0));
}
}

// 只改显示角色，排序和过滤仍交给 SQLite。
QVariant RecordModel::data(const QModelIndex &index, int role) const
{
    const QVariant raw = QSqlQueryModel::data(index, Qt::DisplayRole);
    if (role == Qt::TextAlignmentRole) return int(Qt::AlignCenter);
    if (role == Qt::ForegroundRole) {
        if (index.column() == 3) return raw.toBool() ? QColor("#98f0df") : pink;
        if (index.column() == 1 && raw.toInt() == best) return gold;
    }
    if (role == Qt::DisplayRole) {
        if (index.column() == 2) return durationText(raw.toInt()/1000);
        if (index.column() == 3) return raw.toBool() ? "通关" : "失败";
        if (index.column() == 1 && raw.toInt() == best) return "★ " + raw.toString();
        return raw.toString(); // 保持十进制数字，避免系统区域设置引入其他数字字形。
    }
    return QSqlQueryModel::data(index, role);
}

int MainWindow::itemCount() const
{
    switch (page) {
    case Home: return 5;
    case Paused: return 4;
    case Settings: case Records: return 6;
    case Result: return 2;
    default: return 1;
    }
}

// 同一份逻辑矩形同时用于绘制和鼠标命中。
QRectF MainWindow::itemRect(int i) const
{
    switch (page) {
    case Home: return {Artwork::Canvas.width()/2.0-164, 279.0+45*i, 328, 45};
    case Paused: return {132, 291.0+63*i, 339, 58};
    case Settings: return {78, 190.0+73*i+(i>=4 ? 28 : 0), i>=4 ? 338.0 : 526.0, 58};
    case Records:
        if (i == 5) return {70, 640, 238, 55};
        return {i < 3 ? 76.0+114*i : 577.0+184*(i-3), 178, i < 3 ? 108.0 : 171.0, 46};
    case About: return {76, 590, 269, 58};
    case Result: return {82, 513.0+66*i, 340, 58};
    default: return {};
    }
}

// 等比缩放后居中，左右或上下留边。鼠标使用它的逆矩阵。
QTransform MainWindow::layoutTransform() const
{
    return Artwork::fit(menu->size());
}

// 使原生表格和滑块跟随手绘画布缩放。
void MainWindow::placeControls()
{
    const auto t = layoutTransform();
    for (int i = 0; i < 2; ++i)
        sliders[i]->setGeometry(t.mapRect(QRectF(286, 200+73*i, 222, 38)).toRect());
    table->setGeometry(t.mapRect(QRectF(78, 246, 852, 369)).toRect());
    table->setFont(face(cn, qMax(11, qRound(17*t.m11()))));
    table->horizontalHeader()->setFont(table->font());
    table->verticalHeader()->setDefaultSectionSize(qRound(46*t.m11()));
    table->horizontalHeader()->setFixedHeight(qRound(46*t.m11()));
}

void MainWindow::select(int item)
{
    if (cursor == item) return;
    previous = cursor;
    cursor = item;
    selection.restart();
    audio.play("select");
    menu->update();
}

// 用同一条分派路径处理点击和键盘确认。
void MainWindow::activate(int direction)
{
    audio.play("confirm");
    if (page == Home) {
        if (cursor == 0) startGame();
        else if (cursor == 1) switchTo(Records);
        else if (cursor == 2) switchTo(Settings);
        else if (cursor == 3) switchTo(About);
        else close();
    } else if (page == Paused) {
        if (cursor == 0) switchTo(Playing);
        else if (cursor == 1) startGame();
        else switchTo(cursor == 2 ? Settings : Home);
    } else if (page == Settings) {
        if (cursor < 2) {
            auto *s = sliders[cursor];
            s->setValue(s->value() + direction*5);
        } else if (cursor == 2) {
            applySettings(!isFullScreen());
        } else if (cursor == 3) {
            game->showFps = !game->showFps;
            applySettings(isFullScreen());
        } else if (cursor == 4) {
            sliders[0]->setValue(35);
            sliders[1]->setValue(55);
            game->showFps = false;
            applySettings(false);
        } else switchTo(backPage);
    } else if (page == Records && cursor != 5) {
        if (cursor < 3) {
            constexpr int values[] = {-1, 1, 0};
            filter = values[cursor];
        } else {
            descending = (cursor == 3) != byScore || !descending;
            byScore = cursor == 3;
        }
        refreshRecords();
    } else if (page == Result && cursor == 0) {
        startGame();
    } else switchTo(Home);
}

// 返回路径独立于重新开局，设置页可以回到原来的暂停菜单。
void MainWindow::back()
{
    if (page == Home) select(4);
    else if (page == Playing) switchTo(Paused);
    else if (page == Paused) switchTo(Playing);
    else switchTo(page == Settings ? backPage : Home);
}

// 主菜单保留整幅金箔山水。用居中描边字的明暗和轻微缩放标明选择。
void MainWindow::paintHome(QPainter &p)
{
    const double mid = Artwork::Canvas.width()/2.0;
    const double time = ambience.elapsed()/1000.0;
    QLinearGradient dusk(0,0,0,756);
    dusk.setColorAt(0,QColor(241,202,173,22));
    dusk.setColorAt(0.42,QColor(83,43,66,18));
    dusk.setColorAt(1,QColor(15,15,28,154));
    p.fillRect(QRect(QPoint(),Artwork::Canvas),dusk);
    // 少量暖色光点模拟远处的流萤，不进入菜单中央的阅读区域。
    for (int i = 0; i < 22; ++i) {
        const double x = 56 + (i*283)%902 + std::sin(time*0.48+i)*11;
        const double y = 535 + (i*73)%210 + std::cos(time*0.56+i)*18;
        const double r = i%5 ? 4.5 : 16.0;
        QRadialGradient light(x,y,r);
        const int alpha = 100 + int(63*std::sin(i*1.7+time));
        light.setColorAt(0,QColor(255,228,148,alpha));
        light.setColorAt(0.35,QColor(255,167,69,alpha/3));
        light.setColorAt(1,Qt::transparent);
        p.fillRect(QRectF(x-r,y-r,2*r,2*r),light);
    }

    p.setOpacity(qMin(1.0,animation.elapsed()/300.0));
    auto centered = [&](QRectF box, const QString &word, const QFont &font, QColor ink) {
        p.setPen(ink);
        p.setFont(font);
        p.drawText(box,Qt::AlignCenter,word);
    };
    const QColor ink("#361b2b");
    const QRectF title(mid-163,93,326,115);
    centered(title.translated(1,2),"幻月谭",face("Ma Shan Zheng",94,6),QColor("#ffedbb"));
    centered(title,"幻月谭",face("Ma Shan Zheng",94,6),ink);
    const QRectF sign(mid+149,137,22,43);
    p.fillRect(sign,QColor("#a52b2a"));
    centered(sign,"镜\n湖",face("KaiTi",16),ivory);
    centered({mid-200,202,400,30},"LUNAR PHANTASM",face(roman,16,4),ink);

    static const QStringList labels{"Start Game","Player Record","Settings","About","Exit Game"};
    const double t = 1-std::pow(1-qMin(1.0,selection.elapsed()/150.0),3);
    for (int i=0; i<labels.size(); ++i) {
        const double weight = i == cursor ? t : i == previous ? 1-t : 0;
        const auto c = itemRect(i).center();
        p.save();
        p.translate(c);
        p.scale(1+0.058*weight,1+0.058*weight);
        const int luminance = 158 + qRound(97*weight);
        const QColor fill(luminance,luminance,luminance);
        Artwork::outlined(p,labels[i],Artwork::display(34),{},fill,4.4);
        p.restore();
    }
    if (!warning.isEmpty())
        centered({42,681,924,40},QFontMetrics(face(cn,16)).elidedText(warning,Qt::ElideRight,920),
                 face(cn,16),ivory);
}

// 只读绘制。先合成背景，再绘制当前页的静态内容，最后叠加通用菜单项。
void MainWindow::paintMenu()
{
    QPainter p(menu);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    p.fillRect(menu->rect(), QColor("#06091a"));
    p.setTransform(layoutTransform());
    const QRect canvas(QPoint(),Artwork::Canvas);
    p.setClipRect(canvas);
    if (page == Paused) {
        // 暂停时截取的是整个窗口，缩放前先裁去留边。
        const auto size = canvas.size().scaled(frozen.size(), Qt::KeepAspectRatio);
        QRect source(QPoint(), size);
        source.moveCenter(frozen.rect().center());
        p.drawPixmap(canvas, frozen, source);
        p.fillRect(canvas, QColor(7,6,29,161));
    } else {
        const auto size = canvas.size().scaled(art.size(),Qt::KeepAspectRatio);
        QRect crop(QPoint(),size);
        crop.moveCenter(art.rect().center());
        p.drawPixmap(canvas,art,crop);
        if (page == Home) {
            paintHome(p);
            return;
        }
        p.fillRect(canvas,QColor(30,10,43,68));
        if (page == Records) p.fillRect(canvas, QColor(8,9,35,211));
    }
    QLinearGradient shade(0,0,835,0);
    shade.setColorAt(0,QColor(14,9,32,233));
    shade.setColorAt(0.66,QColor(32,14,43,194));
    shade.setColorAt(1,Qt::transparent);
    if (page != Records) {
        p.setOpacity(page == Paused ? 0.48 : 1.0);
        p.fillRect(canvas,shade);
        p.setOpacity(1);
    }
    const double fade = qMin(1.0,animation.elapsed()/300.0);
    p.setOpacity(fade);
    auto text = [&](int x,int y,QString word,QFont font,QColor color=ivory) {
        p.setFont(font);
        p.setPen(color);
        p.drawText(x,y,word);
    };
    auto rule = [&](int x,int y,int width) {
        QLinearGradient ink(x,0,x+width,0);
        ink.setColorAt(0,gold);
        ink.setColorAt(1,Qt::transparent);
        p.fillRect(x,y,width,1,ink);
    };
    QStringList labels;
    QStringList translations;
    if (page == Paused) {
        text(144,213,"PAUSED",face(roman,54,6));
        text(149,253,"暂  停    /    镜 湖 参 道",face(cn,17,2),gold);
        labels = {"Resume","Restart","Settings","Main Menu"};
        translations = {"继续游戏","重新开始","游戏设置","返回主菜单"};
    } else if (page == Settings) {
        text(80,106,"Settings",face(roman,58,2));
        text(334,105,"游戏设置",face("KaiTi",26,3),gold);
        rule(82,144,514);
        labels = {"背景音乐","游戏音效","全屏模式","显示帧率","Defaults","Back"};
        translations = {"","","","","恢复默认","返回"};
    } else if (page == About) {
        text(80,111,"About",face(roman,56,3));
        text(280,107,"关于作品",face("KaiTi",26,3),gold);
        rule(82,144,485);
        text(82,207,"幻月谭   /   Lunar Phantasm",face(cn,24),gold);
        text(82,251,"基于 Qt 框架的二维弹幕射击游戏设计与实现",face(cn,19));
        text(82,288,"单人纵向弹幕  ·  镜湖参道  ·  Qt 6 Widgets",face(cn,17),mist);
        const QStringList keys{"方向键  /  WASD","自动射击","Shift","X","Esc"};
        const QStringList actions{"移动","进入战斗后自动连射","低速移动，红点为受击范围","消耗符卡，清除敌方弹幕","暂停或继续"};
        for (int i=0; i<keys.size(); ++i) {
            text(82,351+i*43,keys[i],face(cn,18),gold);
            text(270,351+i*43,actions[i],face(cn,18));
        }
        labels = {"Back"};
        translations = {"返回"};
    } else if (page == Records) {
        text(77,97,"Records",face(roman,50,2));
        text(308,95,"历史战绩",face("KaiTi",26,3),gold);
        text(80,146,QString("最高分    %1          通关    %2          总局数    %3")
             .arg(stats.highScore).arg(stats.clears).arg(stats.total),face(cn,19),gold);
        const QString arrow = descending ? "   ↓" : "   ↑";
        labels = {"全部","通关","失败", byScore ? "按分数"+arrow : "按分数",
                  byScore ? "按日期" : "按日期"+arrow, "Back"};
        translations = {"","","","","","返回"};
        if (model.rowCount()==0)
            text(460,451,"暂无符合条件的战绩",face(cn,21),ivory);
    } else if (page == Result) {
        const auto &e = game->engine;
        text(82,120,e.cleared ? "STAGE CLEAR" : "GAME OVER",face(roman,54,2),e.cleared ? gold : pink);
        text(84,181,newBest ? "最高纪录更新   /   NEW RECORD" : "本局得分   /   SCORE",face(cn,18,2),gold);
        const double progress = qMin(1.0,animation.elapsed()/800.0);
        text(79,266,QString("%1").arg(qRound(e.score*(1-std::pow(1-progress,3))),9,10,QChar('0')),
             face("Cambria",72,3));
        rule(82,293,490);
        const QStringList names{"游戏时长","击破敌人","擦弹次数","剩余生命"};
        const QStringList values{durationText(e.frame/60),QString::number(e.kills),
                                 QString::number(e.graze),QString::number(e.lives)};
        for (int i=0;i<4;++i) {
            text(85,344+42*i,names[i],face(cn,19,3),mist);
            text(302,345+42*i,values[i],face(roman,24,2));
        }
        labels = {"Restart","Main Menu"};
        translations = {"重新开始","返回主菜单"};
    }

    // 被选项逐渐向右滑出。筛选页分别标出键盘焦点和已生效的筛选条件。
    for (int i=0; i<labels.size(); ++i) {
        const auto r = itemRect(i);
        const bool active = i == cursor;
        const double progress = 1 - std::pow(1 - qMin(1.0,selection.elapsed()/165.0),3);
        const double weight = active ? progress : i == previous ? 1-progress : 0;
        const int x = qRound(r.left()+38+12*weight);
        const int y = qRound(r.center().y());
        if (weight > 0) {
            p.setOpacity(fade*weight);
            QLinearGradient light(r.left(),0,r.right(),0);
            light.setColorAt(0,Qt::transparent);
            light.setColorAt(0.23,QColor(193,71,114,154));
            light.setColorAt(1,Qt::transparent);
            p.fillRect(r,light);
            crescent(p,QPointF(x-26,y));
            rule(x-9,int(r.bottom())-3,int(r.width())-33);
            p.setOpacity(fade);
        }
        const QColor ink = active ? gold : ivory;
        if (page == Records && i<5) {
            const bool applied = (i<3 && (filter==-1 ? 0 : filter==1 ? 1 : 2)==i) ||
                                 (i>=3 && (byScore ? 3 : 4)==i);
            text(x,y+7,labels[i],face(cn,18),applied ? gold : mist);
            if (applied) p.fillRect(int(r.left())+36,int(r.bottom())-2,49,2,gold);
        } else if (page == Settings && i<4) {
            text(x,y+7,labels[i],face(cn,21),ink);
            const bool on = i==2 ? isFullScreen() : game->showFps;
            text(529,y+7,i<2 ? QString::number(sliders[i]->value())+"%" : on ? "ON" : "OFF",
                 face(roman,20),gold);
        } else {
            text(x,y+10,labels[i],face(roman,active ? 32 : 28),ink);
            p.setFont(face(cn,17,1));
            p.setPen(active ? gold : ivory);
            p.drawText(r.adjusted(0,3,-14,0),Qt::AlignRight | Qt::AlignVCenter,translations[i]);
        }
    }
    if (!warning.isEmpty()) {
        text(71,717,QFontMetrics(face(cn,15)).elidedText(warning,Qt::ElideRight,960),face(cn,15),pink);
    } else if (page == Settings) {
        text(83,706,"← →  调节音量       Z / Enter  切换       Esc  返回",face(cn,16),mist);
    }
}
