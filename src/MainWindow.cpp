#include "MainWindow.h"
#include "Artwork.h"
#include <QFile>
#include <QFontDatabase>
#include <QHeaderView>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QScreen>
#include <QScrollBar>
#include <QSlider>
#include <QStackedWidget>
#include <QTableView>
#include <utility>

// 将数据目录作为参数传入，集成测试可直接使用临时目录。
MainWindow::MainWindow(const QString &dataDir)
    : prefs(dataDir + "/settings.ini", QSettings::IniFormat)
{
    setWindowTitle("幻月谭  ·  Lunar Phantasm");
    setWindowIcon(QIcon(":/assets/icons/moon.png"));
    if (QFontDatabase::addApplicationFont(":/assets/fonts/title.ttf") < 0) qWarning("Title font unavailable");
    QFile style(":/styles/theme.qss");
    if (style.open(QIODevice::ReadOnly))
        setStyleSheet(QString::fromUtf8(style.readAll()));
    art.load(":/assets/backgrounds/menu.jpg");
    stack = new QStackedWidget(this);
    setCentralWidget(stack);
    game = new GameWidget;
    menu = new QWidget;
    stack->addWidget(menu);
    stack->addWidget(game);
    menu->setMouseTracking(true);
    menu->setAttribute(Qt::WA_OpaquePaintEvent);
    table = new QTableView(menu);
    table->setModel(&model);
    table->setShowGrid(false);
    table->setFocusPolicy(Qt::NoFocus);
    table->setAlternatingRowColors(true);
    table->setSelectionMode(QAbstractItemView::NoSelection);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->horizontalHeader()->setSectionsClickable(true);
    connect(table->horizontalHeader(), &QHeaderView::sectionClicked, this, [this](int column) {
        if (column == 0 || column == 1) {
            select(column == 1 ? 3 : 4);
            activate();
        }
    });

    // 控件值也是当前设置的唯一来源，设置恢复与拖动共用一个写入入口。
    for (int i = 0; i < 2; ++i) {
        auto *slider = sliders[i] = new QSlider(Qt::Horizontal, menu);
        slider->setFocusPolicy(Qt::NoFocus);
        slider->setRange(0, 100);
        slider->setValue(prefs.value(i ? "effects" : "music", i ? 55 : 35).toInt());
        connect(slider, &QSlider::sliderPressed, this, [this, i] { select(i); });
        connect(slider, &QSlider::valueChanged, this, [this] { applySettings(isFullScreen()); });
    }
    game->showFps = prefs.value("fps", false).toBool();
    setMinimumSize(672, 454);
    resize(Artwork::Canvas.scaled(screen()->availableGeometry().size() * 0.89, Qt::KeepAspectRatio)
           .boundedTo(Artwork::Canvas));
    if (prefs.value("fullscreen", false).toBool())
        setWindowState(windowState() | Qt::WindowFullScreen);
    audio.setVolumes(sliders[0]->value(), sliders[1]->value());
    if (db.open(dataDir + "/records.sqlite"))
        stats = db.stats();
    if (!db.error().isEmpty())
        warning = "战绩库不可用  ·  " + db.error();
    menu->installEventFilter(this);
    game->installEventFilter(this);
    pulse.setTimerType(Qt::PreciseTimer);
    connect(&pulse, &QTimer::timeout, this, &MainWindow::tick);
    ambience.start();
    switchTo(Home);
}

// 写入设置并立即应用。暂停时只改变显示与声音，不触碰游戏状态。
void MainWindow::applySettings(bool fullscreen)
{
    audio.setVolumes(sliders[0]->value(), sliders[1]->value());
    prefs.setValue("music", sliders[0]->value());
    prefs.setValue("effects", sliders[1]->value());
    prefs.setValue("fps", game->showFps);
    prefs.setValue("fullscreen", fullscreen);
    prefs.sync();
    if (prefs.status() != QSettings::NoError)
        warning = "设置保存失败，请检查数据目录权限";
    if (fullscreen != isFullScreen()) {
        if (fullscreen) showFullScreen();
        else showNormal();
    }
    menu->update();
}

// 每次换页清空按键并丢弃未消费时间，避免从设置返回时突然补跑。
void MainWindow::switchTo(Page next)
{
    if (next == Settings)
        backPage = page;
    if (next == Paused && page == Playing)
        frozen = game->grab();
    if (page == Records && next != Records)
        model.clear();
    page = next;
    cursor = 0; previous = -1;
    held.clear();
    bomb = false;
    if (page == Home) audio.music("menu");
    if (page == Records) refreshRecords();
    table->setVisible(page == Records);
    for (auto *s : sliders) s->setVisible(page == Settings);
    stack->setCurrentWidget(page == Playing ? static_cast<QWidget *>(game) : menu);
    placeControls();
    setFocus();
    selection.start();
    animation.start();
    elapsed.start();
    fpsClock.start();
    paints = 0;
    budget = 0;
    pulse.start(page == Playing ? 8 : 32);
    stack->currentWidget()->update();
}

// 只在新局初始化。继续游戏直接切页，保留实体、分数和计时。
void MainWindow::startGame()
{
    game->engine.reset();
    game->highScore = stats.highScore;
    game->fps = 0;
    audio.music("stage");
    switchTo(Playing);
}

// 渲染与逻辑解耦：引擎固定 60 步/秒，画面每 8ms 刷新一次（约 120 FPS）。
// 纳秒乘以 60 累加，达到十亿就执行一步逻辑；剩余预算作为帧间插值比例，最多追赶 6 帧。
void MainWindow::tick()
{
    if (page != Playing) {
        menu->update();
        return;
    }
    const auto ns = elapsed.nsecsElapsed();
    elapsed.restart();
    budget += qMin<qint64>(ns, 100000000) * GameEngine::Fps;
    auto down = [this](int k) { return held.contains(k); };
    while (budget >= 1000000000 && page == Playing) {
        budget -= 1000000000;
        advance({down(Qt::Key_Left) || down(Qt::Key_A), down(Qt::Key_Right) || down(Qt::Key_D),
                 down(Qt::Key_Up) || down(Qt::Key_W), down(Qt::Key_Down) || down(Qt::Key_S),
                 down(Qt::Key_Shift), std::exchange(bomb, false)});
    }
    if (fpsClock.elapsed() >= 1000) {
        game->fps = qRound(paints * 1000.0 / fpsClock.restart());
        paints = 0;
    }
    game->alpha = qBound(0.0f, float(budget) / 1e9f, 1.0f);
    if (page == Playing) game->update();
}

// 消费当前帧的音效事件。阶段一入场时才换 BGM。
void MainWindow::advance(const Input &input)
{
    if (page != Playing) return;
    auto &e = game->engine;
    e.step(input);
    if (e.phase == 1 && e.phaseFrame == 0) audio.music("boss");
    for (const auto &sound : std::as_const(e.sounds)) audio.play(sound);
    if (e.finished) finishGame();
}

// 只有 Playing 可以结算。写入后立即切页，后续定时器无法再写入这一局。
void MainWindow::finishGame()
{
    const auto &e = game->engine;
    if (page != Playing || !e.finished) return;
    newBest = e.score > stats.highScore;
    if (db.insert({e.score, int(qint64(e.frame) * 1000 / GameEngine::Fps), e.cleared,
                   e.kills, e.graze, e.lives, 3 - e.bombs})) {
        stats = db.stats();
        warning = db.error();
    } else {
        newBest = false;
        warning = "本局战绩未保存  ·  " + db.error();
    }
    switchTo(Result);
}

// 每次筛选和排序都重新查询。表头只影响显示，不改变数据库字段。
void MainWindow::refreshRecords()
{
    model.best = stats.highScore;
    if (!db.load(&model, filter, byScore, descending)) {
        model.clear();
        warning = db.error();
        return;
    }
    const QStringList headers{"游玩日期", "得分", "时间", "结果", "击破", "擦弹"};
    for (int i = 0; i < headers.size(); ++i)
        model.setHeaderData(i, Qt::Horizontal, headers[i]);
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    table->scrollToTop();
}

// 失焦自动暂停，防止 Alt+Tab 时丢失的抬键事件导致粘键。
void MainWindow::changeEvent(QEvent *event)
{
    QMainWindow::changeEvent(event);
    if (page == Playing && event->type() == QEvent::ActivationChange && !isActiveWindow())
        switchTo(Paused);
}

// 忽略系统重复按键，连续移动和连射由每帧读取的集合驱动。
void MainWindow::keyPressEvent(QKeyEvent *event)
{
    const int key = event->key();
    if (event->isAutoRepeat() && (page == Playing || key == Qt::Key_Escape ||
        key == Qt::Key_Z || key == Qt::Key_Return || key == Qt::Key_Enter)) return;
    if (key == Qt::Key_Escape) {
        back();
    } else if (page == Playing) {
        if (key == Qt::Key_X && !held.contains(key)) bomb = true;
        held.insert(key);
    } else if (key == Qt::Key_Up || key == Qt::Key_W) {
        select((cursor + itemCount() - 1) % itemCount());
    } else if (key == Qt::Key_Down || key == Qt::Key_S) {
        select((cursor + 1) % itemCount());
    } else if (key == Qt::Key_Left || key == Qt::Key_Right) {
        const int dir = key == Qt::Key_Right ? 1 : -1;
        if (page == Settings && cursor < 2) activate(dir);
        else if (page == Records) select((cursor + itemCount() + dir) % itemCount());
    } else if (page == Records && (key == Qt::Key_PageDown || key == Qt::Key_PageUp)) {
        table->verticalScrollBar()->triggerAction(key == Qt::Key_PageDown ?
            QAbstractSlider::SliderPageStepAdd : QAbstractSlider::SliderPageStepSub);
    } else if (key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Z) {
        activate();
    } else {
        QMainWindow::keyPressEvent(event);
    }
}

void MainWindow::keyReleaseEvent(QKeyEvent *event)
{
    if (!event->isAutoRepeat()) held.remove(event->key());
}

// 统一接管菜单画布上的绘制与命中测试，原生滑块和表格仍处理自己的事件。
bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == game && event->type() == QEvent::Paint && page == Playing) ++paints;
    if (watched != menu) return false;
    if (event->type() == QEvent::Paint) {
        paintMenu();
        return true;
    }
    if (event->type() == QEvent::Resize) placeControls();
    if (event->type() == QEvent::MouseMove || event->type() == QEvent::MouseButtonPress) {
        auto *m = static_cast<QMouseEvent *>(event);
        const QPointF point = layoutTransform().inverted().map(m->position());
        for (int i = 0; i < itemCount(); ++i) {
            if (!itemRect(i).contains(point)) continue;
            menu->setCursor(Qt::PointingHandCursor);
            select(i);
            if (m->button() == Qt::LeftButton) activate();
            return true;
        }
        menu->unsetCursor();
    }
    return false;
}
