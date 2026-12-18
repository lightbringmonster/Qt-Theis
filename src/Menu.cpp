#include "MainWindow.h"
#include "Artwork.h"
#include <QHeaderView>
#include <QPainter>
#include <QPainterPath>
#include <QSlider>
#include <QTableView>
#include <QTableWidget>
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
    case Home: return 7;
    case Paused: return 4;
    case Settings: return 10;
    case Records: return 6;
    case Result: return game->engine.mode == GameMode::Single ? 3 : 2;
    case Network:
    case Leaderboard: return 1;
    default: return 1;
    }
}

// 同一份逻辑矩形同时用于绘制和鼠标命中。
QRectF MainWindow::itemRect(int i) const
{
    switch (page) {
    case Home: return {Artwork::Canvas.width()/2.0-164, 279.0+45*i, 328, 45};
    case Paused: return {132, 291.0+63*i, 339, 58};
    case Settings: return {78, 168.0+52*i, i>=8 ? 338.0 : 526.0, 44};
    case Records:
        if (i == 5) return {70, 640, 238, 55};
        return {i < 3 ? 76.0+114*i : 577.0+184*(i-3), 178, i < 3 ? 108.0 : 171.0, 46};
    case About: return {76, 590, 269, 58};
    case Network:
    case Leaderboard: return {70, 640, 238, 55};
    case Result:
        if (game->engine.mode == GameMode::Single)
            return {82, 505.0+58*i, 340, 54};
        return {82, 513.0+66*i, 340, 58};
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
    auto applyPageFont = [](QWidget *page, const QFont &font) {
        page->setFont(font);
        const auto children = page->findChildren<QWidget *>();
        for (QWidget *child : children)
            child->setFont(font);
    };
    for (int i = 0; i < 2; ++i)
        sliders[i]->setGeometry(t.mapRect(QRectF(286, 171+52*i, 222, 38)).toRect());
    table->setGeometry(t.mapRect(QRectF(78, 246, 852, 369)).toRect());
    table->setFont(face(cn, qMax(11, qRound(17*t.m11()))));
    table->horizontalHeader()->setFont(table->font());
    table->verticalHeader()->setDefaultSectionSize(qRound(46*t.m11()));
    table->horizontalHeader()->setFixedHeight(qRound(46*t.m11()));
    if (networkPage) {
        networkPage->setGeometry(t.mapRect(QRectF(78, 160, 852, 452)).toRect());
        applyPageFont(networkPage, face(cn, qMax(12, qRound(17 * t.m11()))));
    }
    if (leaderboardPage) {
        leaderboardPage->setGeometry(t.mapRect(QRectF(70, 152, 868, 470)).toRect());
        applyPageFont(leaderboardPage, face(cn, qMax(12, qRound(17 * t.m11()))));
    }
    if (leaderboardTable) {
        leaderboardTable->setFont(face(cn, qMax(12, qRound(17 * t.m11()))));
        leaderboardTable->verticalHeader()->setDefaultSectionSize(qRound(44 * t.m11()));
        leaderboardTable->horizontalHeader()->setFixedHeight(qRound(42 * t.m11()));
    }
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
        else if (cursor == 1) switchTo(Network);
        else if (cursor == 2) switchTo(Leaderboard);
        else if (cursor == 3) switchTo(Records);
        else if (cursor == 4) switchTo(Settings);
        else if (cursor == 5) switchTo(About);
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
            const int step = direction == 0 ? 1 : direction;
            gameMode = GameMode((int(gameMode) + step + 3) % 3);
            applySettings(isFullScreen());
        } else if (cursor == 3) {
            allyDurability = direction == 0
                ? allyDurability % 9 + 1
                : qBound(1, allyDurability + direction, 9);
            applySettings(isFullScreen());
        } else if (cursor == 4) {
            allyRespawnSeconds = direction == 0
                ? allyRespawnSeconds % 10 + 1
                : qBound(1, allyRespawnSeconds + direction, 10);
            applySettings(isFullScreen());
        } else if (cursor == 5) {
            applySettings(!isFullScreen());
        } else if (cursor == 6) {
            game->showFps = !game->showFps;
            applySettings(isFullScreen());
        } else if (cursor == 7) {
            configureAI();
        } else if (cursor == 8) {
            sliders[0]->setValue(35);
            sliders[1]->setValue(55);
            game->showFps = false;
            gameMode = GameMode::Single;
            allyDurability = 3;
            allyRespawnSeconds = 5;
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
    } else if (page == Result) {
        if (cursor == 0) {
            if (game->engine.mode == GameMode::DuoOnline)
                switchTo(Network);
            else
                startGame();
        } else if (game->engine.mode == GameMode::Single && cursor == 1) {
            uploadCurrentScore();
        } else {
            switchTo(Home);
        }
    } else switchTo(Home);
}

// 返回路径独立于重新开局，设置页可以回到原来的暂停菜单。
void MainWindow::back()
{
    if (page == Home) select(itemCount() - 1);
    else if (page == Playing) switchTo(Paused);
    else if (page == Paused) switchTo(Playing);
    else switchTo(page == Settings ? backPage : Home);
}

// 返回 text 的描边贴图：首次或参数变化时按设备分辨率构建，之后只是贴图搬运。
// 文字路径的 addText 与双层描边是菜单页每帧 30ms+ 的主要开销，全部走这里。
MainWindow::Glyph &MainWindow::outlinedText(QPainter &p, const QString &text, const QFont &font,
                                            const QColor &ink, double stroke)
{
    const double zoom = p.deviceTransform().m11();
    const QString key = QString::number(qRound(zoom * 100)) + '/' + text + '/'
        + font.family() + font.styleName() + '/' + QString::number(font.pixelSize()) + '/'
        + QString::number(int(ink.rgba()));
    Glyph &glyph = menuGlyphs[key];
    if (glyph.pix.isNull() || glyph.text != text || glyph.ink != ink
        || glyph.font != font || glyph.stroke != stroke) {
        QPainterPath path;
        path.addText(0, 0, font, text);
        const QRectF box = path.boundingRect();
        const double pad = stroke + 3.2;  // 双层描边加半像素余量
        QPixmap pix(qCeil((box.width() + 2*pad) * zoom),
                    qCeil((box.height() + 2*pad) * zoom));
        pix.fill(Qt::transparent);
        QPainter g(&pix);
        g.scale(zoom, zoom);
        g.translate(pad - box.left(), pad - box.top());
        g.setRenderHint(QPainter::Antialiasing);
        g.strokePath(path, QPen(QColor(27,16,36,95), stroke + 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        g.strokePath(path, QPen(QColor("#180f1e"), stroke, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        g.fillPath(path, ink);
        g.end();
        glyph.pix = pix;
        glyph.text = text;
        glyph.ink = ink;
        glyph.font = font;
        glyph.stroke = stroke;
        glyph.anchor = QPointF(pad + box.width(), pad + box.height()/2);
    }
    return glyph;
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
    {
        // 94px 标题的路径描边同样走缓存：影子层与主层共用一张贴图偏移一次。
        Glyph &glyph = outlinedText(p, "幻月谭", face("Ma Shan Zheng",94,6), QColor("#ffedbb"), 3.0);
        p.save();
        p.resetTransform();
        const QPointF anchor(title.center());
        const double halfW = glyph.anchor.x(), halfH = glyph.anchor.y();
        p.setOpacity(qMin(1.0,animation.elapsed()/300.0) * 0.85);
        p.drawPixmap(QPointF(anchor.x()-halfW+1, anchor.y()-halfH+2), glyph.pix);
        p.setOpacity(qMin(1.0,animation.elapsed()/300.0));
        p.drawPixmap(QPointF(anchor.x()-halfW, anchor.y()-halfH), glyph.pix);
        p.restore();
    }
    const QRectF sign(mid+149,137,22,43);
    p.fillRect(sign,QColor("#a52b2a"));
    centered(sign,"镜\n湖",face("KaiTi",16),ivory);
    centered({mid-200,202,400,30},"LUNAR PHANTASM",face(roman,16,4),ink);

    static const QStringList labels{"Start Game","Network Play","Leaderboard","Player Record",
                                    "Settings","About","Exit Game"};
    const double t = 1-std::pow(1-qMin(1.0,selection.elapsed()/150.0),3);
    for (int i=0; i<labels.size(); ++i) {
        const double weight = i == cursor ? t : i == previous ? 1-t : 0;
        const auto c = itemRect(i).center();
        const int luminance = 158 + qRound(97*weight);
        const QColor fill(luminance,luminance,luminance);
        // 描边文字是设备分辨率贴图，直接在未变换的画笔上平移缩放。
        Glyph &glyph = outlinedText(p, labels[i], Artwork::display(34), fill, 4.4);
        p.save();
        p.resetTransform();
        p.translate(c);
        p.scale(1+0.058*weight,1+0.058*weight);
        const double halfW = glyph.anchor.x(), halfH = glyph.anchor.y();
        p.drawPixmap(QPointF(-halfW,-halfH), glyph.pix);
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
        const bool darkPage = page == Records || page == Network || page == Leaderboard;
        if (darkPage) p.fillRect(canvas, QColor(8,9,35,211));
    }
    QLinearGradient shade(0,0,835,0);
    shade.setColorAt(0,QColor(14,9,32,233));
    shade.setColorAt(0.66,QColor(32,14,43,194));
    shade.setColorAt(1,Qt::transparent);
    const bool darkPage = page == Records || page == Network || page == Leaderboard;
    if (!darkPage) {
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
        labels = {"背景音乐","游戏音效","游戏模式","友机耐久","友机退场","全屏模式","显示帧率",
                  "AI接口配置","Defaults","Back"};
        translations = {"","","","","","","","","恢复默认","返回"};
    } else if (page == About) {
        text(80,111,"About",face(roman,56,3));
        text(280,107,"关于作品",face("KaiTi",26,3),gold);
        rule(82,144,485);
        text(82,207,"幻月谭   /   Lunar Phantasm",face(cn,24),gold);
        text(82,251,"基于 Qt 框架的二维弹幕射击游戏设计与实现",face(cn,19));
        text(82,288,"单人或双人 AI 纵向弹幕  ·  镜湖参道  ·  Qt 6 Widgets",face(cn,17),mist);
        const QStringList keys{"方向键  /  WASD","自动射击","Shift","X","Esc"};
        const QStringList actions{"移动","进入战斗后自动连射","低速移动，红点为受击范围","消耗符卡，清除敌方弹幕","暂停或继续"};
        for (int i=0; i<keys.size(); ++i) {
            text(82,351+i*43,keys[i],face(cn,18),gold);
            text(270,351+i*43,actions[i],face(cn,18));
        }
        text(82,556,"Network Play 支持双人联机；Leaderboard 可登录并上传单人模式成绩。",face(cn,15),mist);
        text(82,579,"Settings 可切换双人 AI、填写接口；AI增强离线时自动回退本地规则。",face(cn,15),mist);
        labels = {"Back"};
        translations = {"返回"};
    } else if (page == Network) {
        text(77,97,"Network",face(roman,50,2));
        text(308,95,"联机对战",face("KaiTi",26,3),gold);
        rule(82,144,485);
        labels = {"Back"};
        translations = {"返回"};
    } else if (page == Leaderboard) {
        text(77,97,"Leaderboard",face(roman,44,2));
        text(482,95,"排行榜",face("KaiTi",26,3),gold);
        rule(82,144,620);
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
        if (e.mode == GameMode::DuoOnline) {
            labels = {"Network","Main Menu"};
            translations = {"再次联机","返回主菜单"};
            text(82,690,"联机对局不计入本地战绩",face(cn,16),mist);
        } else if (e.mode == GameMode::Single) {
            labels = {"Restart","Upload Score","Main Menu"};
            translations = {"重新开始","上传成绩","返回主菜单"};
            if (!resultNotice.isEmpty())
                text(82,690,QFontMetrics(face(cn,16)).elidedText(resultNotice,Qt::ElideRight,840),
                     face(cn,16),resultNoticeError ? pink : gold);
        } else {
            labels = {"Restart","Main Menu"};
            translations = {"重新开始","返回主菜单"};
        }
        if (e.mode != GameMode::Single && e.mode != GameMode::DuoOnline && !e.allyLine.isEmpty())
            text(82,690,QFontMetrics(face(cn,16)).elidedText("AI  " + e.allyLine,Qt::ElideRight,840),
                 face(cn,16),gold);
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
        } else if (page == Settings && i<8) {
            text(x,y+7,labels[i],face(cn,21),ink);
            QString value;
            if (i < 2) {
                value = QString::number(sliders[i]->value()) + "%";
            } else if (i == 2) {
                value = gameMode == GameMode::Single ? QStringLiteral("单人")
                    : gameMode == GameMode::DuoLocal ? QStringLiteral("双人 · 本地AI")
                    : QStringLiteral("双人 · AI增强");
            } else if (i == 3) {
                value = QString::number(allyDurability);
            } else if (i == 4) {
                value = QString::number(allyRespawnSeconds) + " s";
            } else if (i == 7) {
                value = aiConfigStatus();
            } else {
                value = (i == 5 ? isFullScreen() : game->showFps) ? "ON" : "OFF";
            }
            text(529,y+7,value,(i==2 || i==7) ? face(cn,19) : face(roman,20),gold);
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
        text(83,706,"← →  调节音量 / 修改数值       Z / Enter  切换 / 打开       Esc  返回",face(cn,16),mist);
    }
}
