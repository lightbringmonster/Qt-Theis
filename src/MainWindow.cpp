#include "MainWindow.h"
#include "Artwork.h"
#include "LLMAI.h"
#include <QCloseEvent>
#include <QDialog>
#include <QDateTime>
#include <QFile>
#include <QFont>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QHostAddress>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QNetworkInterface>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QScrollBar>
#include <QSlider>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTableView>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QUrl>
#include <QVBoxLayout>
#include <utility>

namespace {
constexpr auto DefaultLLMEndpoint =
    "https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions";
constexpr auto DefaultLLMModel = "qwen3.7-plus";
constexpr quint16 OnlinePort = 19000;
constexpr auto DefaultOnlineServer = "49.233.184.2";

// 环境变量用于现场演示时临时覆盖；未设置时读取本地 settings.ini。
LLMConfig llmConfigFrom(const QSettings &prefs)
{
    auto read = [&prefs](const char *environment, const char *key) {
        QString value = qEnvironmentVariable(environment).trimmed();
        if (value.isEmpty())
            value = prefs.value(QString::fromLatin1(key)).toString().trimmed();
        return value;
    };
    LLMConfig config;
    config.endpoint = read("LUNAR_LLM_ENDPOINT", "llmEndpoint");
    if (config.endpoint.isEmpty())
        config.endpoint = QString::fromLatin1(DefaultLLMEndpoint);
    config.model = read("LUNAR_LLM_MODEL", "llmModel");
    if (config.model.isEmpty())
        config.model = QString::fromLatin1(DefaultLLMModel);
    config.apiKey = read("LUNAR_LLM_API_KEY", "llmApiKey");
    return config;
}

// 房主把局域网 IPv4 地址显示给玩家2；虚拟网卡也会列出，由玩家选择正确的一项。
QStringList localIPv4Addresses()
{
    QStringList result;
    for (const auto &interface : QNetworkInterface::allInterfaces()) {
        const auto flags = interface.flags();
        if (!(flags & QNetworkInterface::IsUp) || !(flags & QNetworkInterface::IsRunning)
            || (flags & QNetworkInterface::IsLoopBack))
            continue;
        for (const auto &entry : interface.addressEntries()) {
            const QHostAddress address = entry.ip();
            if (address.protocol() != QAbstractSocket::IPv4Protocol)
                continue;
            const QString text = address.toString();
            if (!result.contains(text))
                result << text;
        }
    }
    return result;
}

QString leaderboardDuration(int milliseconds)
{
    const int seconds = qMax(0, milliseconds) / 1000;
    return QString::asprintf("%02d:%02d", seconds / 60, seconds % 60);
}

QString leaderboardTime(const QString &iso)
{
    const QDateTime time = QDateTime::fromString(iso, Qt::ISODate);
    return time.isValid()
        ? time.toLocalTime().toString(QStringLiteral("MM-dd HH:mm")) : iso;
}

}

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
    gameMode = GameMode(qBound(0, prefs.value("gameMode", 0).toInt(), 2));
    allyDurability = qBound(1, prefs.value("allyDurability", 3).toInt(), 9);
    allyRespawnSeconds = qBound(1, prefs.value("allyRespawnSeconds", 5).toInt(), 10);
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
    llm = new LLMAI(this);
    connect(llm, &LLMAI::planReady, this, [this](const AllyPlan &plan) {
        auto &e = game->engine;
        if (e.mode != GameMode::DuoLLM)
            return;
        allyAI.setPlan(plan);
        if (!plan.line.isEmpty()) {
            e.allyLine = plan.line;
            e.allyLineFrames = 4 * GameEngine::Fps;
        }
        if (page == Playing)
            game->update();
        else if (page == Result)
            menu->update();
    });
    online = new OnlineSession(this);
    online->setDataDirectory(dataDir);
    connect(online, &OnlineSession::desync, this, [this](quint64 tick) {
        if (!onlineActive)
            return;
        onlineActive = false;
        online->abort();
        warning = QStringLiteral("联机不同步（第 %1 帧），对局已中止").arg(tick);
        switchTo(Home);
    });
    connect(online, &OnlineSession::error, this, [this](const QString &message) {
        if (!onlineActive)
            return;
        onlineActive = false;
        online->abort();
        warning = QStringLiteral("联机中断：") + message;
        switchTo(Home);
    });
    connect(online, &OnlineSession::peerLeft, this, [this] {
        if (!onlineActive)
            return;
        onlineActive = false;
        online->abort();
        warning = QStringLiteral("对方已退出对局");
        switchTo(Home);
    });
    leaderboard = new LeaderboardClient(&prefs, this);
    buildNetworkPage();
    buildLeaderboardPage();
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
    prefs.setValue("gameMode", int(gameMode));
    prefs.setValue("allyDurability", allyDurability);
    prefs.setValue("allyRespawnSeconds", allyRespawnSeconds);
    prefs.sync();
    if (prefs.status() != QSettings::NoError)
        warning = "设置保存失败，请检查数据目录权限";
    if (fullscreen != isFullScreen()) {
        if (fullscreen) showFullScreen();
        else showNormal();
    }
    menu->update();
}

QString MainWindow::aiConfigStatus() const
{
    const LLMConfig config = llmConfigFrom(prefs);
    const QUrl url(config.endpoint);
    return config.complete() && url.isValid()
        && (url.scheme() == "http" || url.scheme() == "https")
        ? QStringLiteral("已配置") : QStringLiteral("未配置");
}

// 只保存本机接口配置；API Key 使用密码输入框，不进入日志或仓库。
void MainWindow::configureAI()
{
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("AI 接口配置"));
    dialog.setMinimumWidth(560);
    auto *layout = new QVBoxLayout(&dialog);
    auto *form = new QFormLayout;
    auto *endpoint = new QLineEdit(&dialog);
    endpoint->setObjectName("llmEndpoint");
    endpoint->setPlaceholderText("https://.../compatible-mode/v1/chat/completions");
    auto *model = new QLineEdit(&dialog);
    model->setObjectName("llmModel");
    model->setPlaceholderText("qwen3.7-plus");
    auto *key = new QLineEdit(&dialog);
    key->setObjectName("llmApiKey");
    key->setEchoMode(QLineEdit::Password);
    key->setPlaceholderText("sk-...");
    const LLMConfig current = llmConfigFrom(prefs);
    endpoint->setText(current.endpoint);
    model->setText(current.model);
    key->setText(current.apiKey);
    form->addRow(QStringLiteral("Endpoint"), endpoint);
    form->addRow(QStringLiteral("模型"), model);
    form->addRow(QStringLiteral("API Key"), key);
    layout->addLayout(form);
    auto *hint = new QLabel(QStringLiteral(
        "例如千问（北京）：https://<WorkspaceId>.cn-beijing.maas.aliyuncs.com/compatible-mode/v1/chat/completions，"
        "或默认地址 https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions。\n"
        "Key 只保存在本机 settings.ini；环境变量 LUNAR_LLM_* 优先于这里保存的值。"), &dialog);
    hint->setWordWrap(true);
    hint->setObjectName("llmHint");
    layout->addWidget(hint);
    auto *status = new QLabel(&dialog);
    status->setObjectName("llmTestStatus");
    status->setWordWrap(true);
    layout->addWidget(status);
    auto *buttons = new QHBoxLayout;
    auto *clear = new QPushButton(QStringLiteral("清除配置"), &dialog);
    clear->setObjectName("llmClear");
    auto *test = new QPushButton(QStringLiteral("测试连接"), &dialog);
    test->setObjectName("llmTest");
    auto *cancel = new QPushButton(QStringLiteral("取消"), &dialog);
    cancel->setObjectName("llmCancel");
    auto *save = new QPushButton(QStringLiteral("保存"), &dialog);
    save->setObjectName("llmSave");
    save->setDefault(true);
    buttons->addWidget(clear);
    buttons->addWidget(test);
    buttons->addStretch();
    buttons->addWidget(cancel);
    buttons->addWidget(save);
    layout->addLayout(buttons);
    auto currentConfig = [&] {
        LLMConfig config;
        config.endpoint = endpoint->text().trimmed();
        config.model = model->text().trimmed();
        config.apiKey = key->text().trimmed();
        return config;
    };
    auto validationError = [](const LLMConfig &config) {
        if (config.endpoint.isEmpty() || config.model.isEmpty() || config.apiKey.isEmpty())
            return QStringLiteral("请完整填写 Endpoint、模型和 API Key。");
        const QUrl url(config.endpoint);
        if (!url.isValid() || (url.scheme() != "http" && url.scheme() != "https"))
            return QStringLiteral("请填写完整的 http(s) Endpoint，或点击“清除配置”。");
        return QString();
    };

    auto *probe = new LLMProbe(&dialog);
    auto setBusy = [&](bool busy) {
        endpoint->setEnabled(!busy);
        model->setEnabled(!busy);
        key->setEnabled(!busy);
        clear->setEnabled(!busy);
        test->setEnabled(!busy);
        save->setEnabled(!busy);
    };
    connect(test, &QPushButton::clicked, &dialog, [&] {
        const LLMConfig config = currentConfig();
        const QString error = validationError(config);
        if (!error.isEmpty()) {
            status->setStyleSheet(QStringLiteral("color:#ffb3c7;"));
            status->setText(error);
            return;
        }
        status->setStyleSheet(QStringLiteral("color:#ffdc9c;"));
        status->setText(QStringLiteral("正在测试连接…"));
        setBusy(true);
        if (!probe->start(config)) {
            setBusy(false);
            status->setStyleSheet(QStringLiteral("color:#ffb3c7;"));
            status->setText(QStringLiteral("无法启动测试，请检查配置。"));
        }
    });
    connect(probe, &LLMProbe::finished, &dialog, [&](bool ok, const QString &message) {
        setBusy(false);
        status->setStyleSheet(ok ? QStringLiteral("color:#b8ffcf;")
                                 : QStringLiteral("color:#ffb3c7;"));
        status->setText(message);
    });

    bool accepted = false;
    connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(clear, &QPushButton::clicked, &dialog, [&] {
        endpoint->clear();
        model->clear();
        key->clear();
        accepted = true;
        dialog.accept();
    });
    connect(save, &QPushButton::clicked, &dialog, [&]() {
        const LLMConfig config = currentConfig();
        if (config.endpoint.isEmpty() && config.model.isEmpty() && config.apiKey.isEmpty()) {
            accepted = true;
            dialog.accept();
            return;
        }
        const QString error = validationError(config);
        if (!error.isEmpty()) {
            QMessageBox::warning(&dialog, QStringLiteral("AI 接口配置"), error);
            return;
        }
        accepted = true;
        dialog.accept();
    });
    if (dialog.exec() != QDialog::Accepted || !accepted)
        return;
    prefs.setValue("llmEndpoint", endpoint->text().trimmed());
    prefs.setValue("llmModel", model->text().trimmed());
    prefs.setValue("llmApiKey", key->text().trimmed());
    prefs.sync();
    if (prefs.status() != QSettings::NoError)
        warning = QStringLiteral("AI 配置保存失败，请检查数据目录权限");
    llm->configure(llmConfigFrom(prefs));
    menu->update();
}

// 每次换页清空按键并丢弃未消费时间，避免从设置返回时突然补跑。
void MainWindow::switchTo(Page next)
{
    if (page == Result && next == Home) {
        online->abort();
        onlineActive = false;
    }
    if ((page == Network && next != Network && next != Playing)
        || (next == Network && page != Network)) {
        online->abort();
        onlineActive = false;
    }
    if (page == Leaderboard && next != Leaderboard)
        leaderboardUploadPending = false;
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
    if (networkPage) networkPage->setVisible(page == Network);
    if (leaderboardPage) leaderboardPage->setVisible(page == Leaderboard);
    for (auto *s : sliders) s->setVisible(page == Settings);
    stack->setCurrentWidget(page == Playing ? static_cast<QWidget *>(game) : menu);
    placeControls();
    setFocus();
    if (page == Network) {
        setNetworkStatus(QStringLiteral("选择局域网或服务器，创建房间或输入房间号加入。"), false);
        // 打开联机页时重新收集房间宣告，列表从空开始。
        if (networkRooms)
            networkRooms->setRowCount(0);
        online->startDiscovery();
    } else if (page == Leaderboard) {
        refreshLeaderboardAccount();
        if (leaderboardUploadPending && leaderboard->isLoggedIn())
            uploadPendingScore();
        else
            loadLeaderboard(leaderboardUploadPending
                ? QStringLiteral("请先登录或注册，登录后会自动上传本局成绩。") : QString());
    }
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
    online->abort();
    onlineActive = false;
    resultNotice.clear();
    resultNoticeError = false;
    leaderboardUploadPending = false;
    llm->cancel();
    llm->configure(gameMode == GameMode::DuoLLM ? llmConfigFrom(prefs) : LLMConfig{});
    game->engine.mode = gameMode;
    game->engine.allySettings.durability = allyDurability;
    game->engine.allySettings.respawnFrames = allyRespawnSeconds * GameEngine::Fps;
    game->engine.reset();
    allyAI.reset();
    lowHealthAnnounced = false;
    game->highScore = stats.highScore;
    game->fps = 0;
    audio.music("stage");
    switchTo(Playing);
    if (gameMode != GameMode::Single)
        allyEvent(AllyEvent::Start);
}

void MainWindow::startOnlineGame(const OnlineConfig &config)
{
    llm->cancel();
    onlineActive = true;
    resultNotice.clear();
    resultNoticeError = false;
    leaderboardUploadPending = false;
    auto &e = game->engine;
    e.mode = GameMode::DuoOnline;
    e.allySettings.durability = qBound(1, config.allyDurability, 9);
    e.allySettings.respawnFrames = qBound(1, config.allyRespawnSeconds, 10) * GameEngine::Fps;
    e.reset();
    allyAI.reset();
    lowHealthAnnounced = false;
    game->highScore = stats.highScore;
    game->fps = 0;
    audio.music("stage");
    switchTo(Playing);
    online->begin();
}

void MainWindow::buildNetworkPage()
{
    networkPage = new QWidget(menu);
    networkPage->setObjectName(QStringLiteral("networkPage"));
    auto *layout = new QVBoxLayout(networkPage);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    auto *tabs = new QTabWidget(networkPage);
    tabs->setObjectName(QStringLiteral("networkTabs"));

    auto *lan = new QWidget(tabs);
    auto *lanLayout = new QVBoxLayout(lan);
    lanLayout->setContentsMargins(16, 16, 16, 16);
    lanLayout->setSpacing(8);
    const QStringList ips = localIPv4Addresses();
    auto *lanInfo = new QLabel(lan);
    lanInfo->setObjectName(QStringLiteral("mutedLabel"));
    lanInfo->setWordWrap(true);
    lanInfo->setText(ips.isEmpty()
        ? QStringLiteral("本机局域网 IP 未找到，请用 ipconfig 查看。房间会自动广播，防火墙需放行本程序。")
        : QStringLiteral("本机局域网 IP：%1\n同一局域网的玩家会自动看到本机创建的房间；Windows 防火墙需允许本程序。")
              .arg(ips.join(QStringLiteral(", "))));
    lanLayout->addWidget(lanInfo);
    auto *lanForm = new QFormLayout;
    auto *lanNameEdit = new QLineEdit(lan);
    lanNameEdit->setObjectName(QStringLiteral("networkLanName"));
    lanNameEdit->setPlaceholderText(QStringLiteral("玩家1"));
    lanNameEdit->setMaxLength(12);
    lanNameEdit->setText(prefs.value(QStringLiteral("playerName"), QStringLiteral("玩家1")).toString());
    lanForm->addRow(QStringLiteral("昵称"), lanNameEdit);
    lanLayout->addLayout(lanForm);
    auto *lanCreate = new QPushButton(QStringLiteral("创建局域网房间"), lan);
    lanCreate->setObjectName(QStringLiteral("networkLanCreate"));
    lanLayout->addWidget(lanCreate);
    auto *lanRooms = networkRooms = new QTableWidget(lan);
    lanRooms->setObjectName(QStringLiteral("networkRooms"));
    lanRooms->setColumnCount(2);
    lanRooms->setHorizontalHeaderLabels({QStringLiteral("昵称"), QStringLiteral("主机")});
    lanRooms->verticalHeader()->hide();
    lanRooms->setShowGrid(false);
    lanRooms->setEditTriggers(QAbstractItemView::NoEditTriggers);
    lanRooms->setSelectionBehavior(QAbstractItemView::SelectRows);
    lanRooms->setSelectionMode(QAbstractItemView::SingleSelection);
    lanRooms->setFocusPolicy(Qt::NoFocus);
    lanRooms->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    lanRooms->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    lanRooms->setMinimumHeight(120);
    lanLayout->addWidget(lanRooms);
    auto *lanHint = new QLabel(
        QStringLiteral("点击房间即可加入；也可以在下方填房主 IP 手动加入。"), lan);
    lanHint->setObjectName(QStringLiteral("mutedLabel"));
    lanHint->setWordWrap(true);
    lanLayout->addWidget(lanHint);
    auto *lanJoinForm = new QFormLayout;
    auto *lanHostEdit = new QLineEdit(lan);
    lanHostEdit->setObjectName(QStringLiteral("networkLanHost"));
    lanHostEdit->setPlaceholderText(QStringLiteral("房主的局域网 IP"));
    lanJoinForm->addRow(QStringLiteral("房主 IP"), lanHostEdit);
    lanLayout->addLayout(lanJoinForm);
    auto *lanJoin = new QPushButton(QStringLiteral("手动加入"), lan);
    lanJoin->setObjectName(QStringLiteral("networkLanJoin"));
    lanLayout->addWidget(lanJoin);
    lanLayout->addStretch();
    tabs->addTab(lan, QStringLiteral("局域网"));

    auto *server = new QWidget(tabs);
    auto *serverLayout = new QVBoxLayout(server);
    serverLayout->setContentsMargins(16, 16, 16, 16);
    serverLayout->setSpacing(8);
    auto *serverForm = new QFormLayout;
    auto *serverAddrEdit = new QLineEdit(QString::fromLatin1(DefaultOnlineServer), server);
    serverAddrEdit->setObjectName(QStringLiteral("networkServerAddress"));
    auto *serverCodeEdit = new QLineEdit(server);
    serverCodeEdit->setObjectName(QStringLiteral("networkServerCode"));
    serverCodeEdit->setPlaceholderText(QStringLiteral("加入时填写 6 位房间号"));
    serverCodeEdit->setMaxLength(6);
    serverForm->addRow(QStringLiteral("服务器地址"), serverAddrEdit);
    serverForm->addRow(QStringLiteral("房间号"), serverCodeEdit);
    serverLayout->addLayout(serverForm);
    auto *serverHint = new QLabel(
        QStringLiteral("端口固定 %1/TCP；创建房间时由服务器生成房间号，加入时填写该房间号。").arg(int(OnlinePort)),
        server);
    serverHint->setObjectName(QStringLiteral("mutedLabel"));
    serverHint->setWordWrap(true);
    serverLayout->addWidget(serverHint);
    auto *serverButtons = new QHBoxLayout;
    auto *serverCreate = new QPushButton(QStringLiteral("创建服务器房间"), server);
    serverCreate->setObjectName(QStringLiteral("networkServerCreate"));
    auto *serverJoin = new QPushButton(QStringLiteral("加入服务器房间"), server);
    serverJoin->setObjectName(QStringLiteral("networkServerJoin"));
    serverButtons->addWidget(serverCreate);
    serverButtons->addWidget(serverJoin);
    serverLayout->addLayout(serverButtons);
    serverLayout->addStretch();
    tabs->addTab(server, QStringLiteral("服务器"));
    layout->addWidget(tabs, 1);

    networkStatus = new QLabel(networkPage);
    networkStatus->setObjectName(QStringLiteral("networkStatus"));
    networkStatus->setWordWrap(true);
    networkStatus->setMinimumHeight(30);
    layout->addWidget(networkStatus);
    auto *note = new QLabel(
        QStringLiteral("联机对局不能暂停；对局中按 Esc 不会暂停。关闭窗口会结束对局。"), networkPage);
    note->setObjectName(QStringLiteral("mutedLabel"));
    note->setWordWrap(true);
    layout->addWidget(note);

    auto currentOnlineConfig = [this] {
        OnlineConfig config;
        config.allyDurability = allyDurability;
        config.allyRespawnSeconds = allyRespawnSeconds;
        return config;
    };
    // 点击房间行直接加入该房间的 TCP 端口，房间号取自宣告。
    connect(lanRooms, &QTableWidget::cellClicked, this, [this, lanRooms](int row, int) {
        const auto *hostItem = lanRooms->item(row, 1);
        if (!hostItem)
            return;
        const QString key = hostItem->data(Qt::UserRole).toString();
        if (key.isEmpty())
            return;
        const int sep = key.lastIndexOf(':');
        if (sep < 0)
            return;
        setNetworkStatus(QStringLiteral("正在加入局域网房间…"), false);
        online->joinLan(key.left(sep), quint16(key.mid(sep + 1).toInt()),
                        lanRooms->item(row, 1)->data(Qt::UserRole + 1).toString());
    });
    connect(lanCreate, &QPushButton::clicked, this, [this, lanNameEdit, currentOnlineConfig] {
        const QString name = lanNameEdit->text().trimmed();
        prefs.setValue(QStringLiteral("playerName"), name);
        prefs.sync();
        setNetworkStatus(QStringLiteral("正在创建局域网房间…"), false);
        online->hostLan(0, currentOnlineConfig(), name);
    });
    connect(lanJoin, &QPushButton::clicked, this, [this, lanHostEdit] {
        const QString host = lanHostEdit->text().trimmed();
        if (host.isEmpty()) {
            setNetworkStatus(QStringLiteral("请填写房主 IP"), true);
            return;
        }
        setNetworkStatus(QStringLiteral("正在加入局域网房间…"), false);
        online->joinLanByProbe(host);
    });
    connect(serverCreate, &QPushButton::clicked, this,
            [this, serverAddrEdit, currentOnlineConfig] {
        const QString address = serverAddrEdit->text().trimmed();
        if (address.isEmpty()) {
            setNetworkStatus(QStringLiteral("请填写服务器地址"), true);
            return;
        }
        setNetworkStatus(QStringLiteral("正在连接服务器…"), false);
        online->hostServer(address, OnlinePort, currentOnlineConfig());
    });
    connect(serverJoin, &QPushButton::clicked, this, [this, serverAddrEdit, serverCodeEdit] {
        const QString address = serverAddrEdit->text().trimmed();
        const QString code = serverCodeEdit->text().trimmed();
        if (address.isEmpty() || code.isEmpty()) {
            setNetworkStatus(QStringLiteral("请填写服务器地址和房间号"), true);
            return;
        }
        setNetworkStatus(QStringLiteral("正在加入服务器房间…"), false);
        online->joinServer(address, OnlinePort, code);
    });
    connect(online, &OnlineSession::statusChanged, this, [this](const QString &text) {
        if (page == Network)
            setNetworkStatus(text, false);
    });
    connect(online, &OnlineSession::error, this, [this](const QString &message) {
        if (page == Network && !onlineActive)
            setNetworkStatus(message, true);
    });
    connect(online, &OnlineSession::matched, this, [this](const OnlineConfig &config, bool) {
        if (page == Network)
            startOnlineGame(config);
    });
    // 房间宣告到达/超时时维护房间列表；离开联机页再回来时重新收集。
    connect(online, &OnlineSession::roomFound, this, [this, lanRooms](
                const QString &key, const QString &address, quint16, const QString &name,
                const QString &code) {
        if (page != Network)
            return;
        int row = -1;
        for (int i = 0; i < lanRooms->rowCount() && row < 0; ++i)
            if (lanRooms->item(i, 1) && lanRooms->item(i, 1)->data(Qt::UserRole).toString() == key)
                row = i;
        if (row < 0) {
            row = lanRooms->rowCount();
            lanRooms->insertRow(row);
            lanRooms->setItem(row, 0, new QTableWidgetItem);
            auto *hostItem = new QTableWidgetItem(address);
            hostItem->setData(Qt::UserRole, key);
            lanRooms->setItem(row, 1, hostItem);
        }
        lanRooms->item(row, 0)->setText(name);
        lanRooms->item(row, 1)->setData(Qt::UserRole + 1, code);
    });
    connect(online, &OnlineSession::roomExpired, this, [this, lanRooms](const QString &key) {
        for (int i = 0; i < lanRooms->rowCount(); ++i)
            if (lanRooms->item(i, 1)
                && lanRooms->item(i, 1)->data(Qt::UserRole).toString() == key) {
                lanRooms->removeRow(i);
                return;
            }
    });
    networkPage->setVisible(false);
}

void MainWindow::setNetworkStatus(const QString &text, bool error)
{
    if (!networkStatus)
        return;
    networkStatus->setStyleSheet(error ? QStringLiteral("color:#ffb3c7;")
                                       : QStringLiteral("color:#fff6e8;"));
    networkStatus->setText(text);
}

void MainWindow::buildLeaderboardPage()
{
    leaderboardPage = new QWidget(menu);
    leaderboardPage->setObjectName(QStringLiteral("leaderboardPage"));
    auto *layout = new QVBoxLayout(leaderboardPage);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    auto *top = new QHBoxLayout;
    auto *serverLabel = new QLabel(
        QStringLiteral("服务器：") + leaderboard->baseUrl().toString(), leaderboardPage);
    serverLabel->setObjectName(QStringLiteral("mutedLabel"));
    top->addWidget(serverLabel);
    top->addStretch();
    leaderboardRefreshButton = new QPushButton(QStringLiteral("刷新"), leaderboardPage);
    leaderboardRefreshButton->setObjectName(QStringLiteral("leaderboardRefresh"));
    top->addWidget(leaderboardRefreshButton);
    layout->addLayout(top);

    auto *accountRow = new QHBoxLayout;
    leaderboardAccountLabel = new QLabel(leaderboardPage);
    leaderboardAccountLabel->setObjectName(QStringLiteral("leaderboardAccount"));
    accountRow->addWidget(leaderboardAccountLabel);
    accountRow->addStretch();
    leaderboardUploadButton = new QPushButton(QStringLiteral("上传本局成绩"), leaderboardPage);
    leaderboardUploadButton->setObjectName(QStringLiteral("leaderboardUpload"));
    leaderboardUploadButton->setVisible(false);
    accountRow->addWidget(leaderboardUploadButton);
    leaderboardLogoutButton = new QPushButton(QStringLiteral("退出登录"), leaderboardPage);
    leaderboardLogoutButton->setObjectName(QStringLiteral("leaderboardLogout"));
    accountRow->addWidget(leaderboardLogoutButton);
    layout->addLayout(accountRow);

    leaderboardLoginPane = new QWidget(leaderboardPage);
    leaderboardLoginPane->setObjectName(QStringLiteral("leaderboardLoginPane"));
    auto *loginForm = new QFormLayout(leaderboardLoginPane);
    loginForm->setContentsMargins(0, 0, 0, 0);
    leaderboardUserEdit = new QLineEdit(leaderboardLoginPane);
    leaderboardUserEdit->setObjectName(QStringLiteral("leaderboardUser"));
    leaderboardUserEdit->setPlaceholderText(QStringLiteral("2–16 位中文、字母、数字或下划线"));
    leaderboardUserEdit->setMaxLength(16);
    leaderboardPasswordEdit = new QLineEdit(leaderboardLoginPane);
    leaderboardPasswordEdit->setObjectName(QStringLiteral("leaderboardPass"));
    leaderboardPasswordEdit->setEchoMode(QLineEdit::Password);
    leaderboardPasswordEdit->setPlaceholderText(QStringLiteral("至少 6 位"));
    leaderboardPasswordEdit->setMaxLength(128);
    auto *authButtons = new QHBoxLayout;
    leaderboardLoginButton = new QPushButton(QStringLiteral("登录"), leaderboardLoginPane);
    leaderboardLoginButton->setObjectName(QStringLiteral("leaderboardLogin"));
    leaderboardRegisterButton = new QPushButton(QStringLiteral("注册新账号"), leaderboardLoginPane);
    leaderboardRegisterButton->setObjectName(QStringLiteral("leaderboardRegister"));
    authButtons->addWidget(leaderboardLoginButton);
    authButtons->addWidget(leaderboardRegisterButton);
    authButtons->addStretch();
    loginForm->addRow(QStringLiteral("用户名"), leaderboardUserEdit);
    loginForm->addRow(QStringLiteral("密码"), leaderboardPasswordEdit);
    loginForm->addRow(QString(), authButtons);
    layout->addWidget(leaderboardLoginPane);

    leaderboardStatusLabel = new QLabel(leaderboardPage);
    leaderboardStatusLabel->setObjectName(QStringLiteral("leaderboardStatus"));
    leaderboardStatusLabel->setWordWrap(true);
    leaderboardStatusLabel->setMinimumHeight(28);
    layout->addWidget(leaderboardStatusLabel);

    leaderboardTable = new QTableWidget(leaderboardPage);
    leaderboardTable->setObjectName(QStringLiteral("leaderboardTable"));
    leaderboardTable->setColumnCount(8);
    leaderboardTable->setHorizontalHeaderLabels(QStringList{
        QStringLiteral("名次"), QStringLiteral("玩家"), QStringLiteral("分数"),
        QStringLiteral("结果"), QStringLiteral("击破"), QStringLiteral("擦弹"),
        QStringLiteral("时长"), QStringLiteral("上传时间")});
    leaderboardTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    leaderboardTable->setSelectionMode(QAbstractItemView::NoSelection);
    leaderboardTable->setAlternatingRowColors(true);
    leaderboardTable->setFocusPolicy(Qt::NoFocus);
    leaderboardTable->verticalHeader()->setVisible(false);
    leaderboardTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    layout->addWidget(leaderboardTable, 1);

    auto *note = new QLabel(
        QStringLiteral("只接收单人模式成绩；每个账号只显示自己的最高分。"
                       "密码在服务器端加盐哈希保存，本机只保存登录令牌。"),
        leaderboardPage);
    note->setObjectName(QStringLiteral("mutedLabel"));
    note->setWordWrap(true);
    layout->addWidget(note);

    connect(leaderboardRefreshButton, &QPushButton::clicked, this, [this] {
        loadLeaderboard();
    });
    connect(leaderboardLoginButton, &QPushButton::clicked, this, [this] {
        submitLeaderboardAuth(false);
    });
    connect(leaderboardRegisterButton, &QPushButton::clicked, this, [this] {
        submitLeaderboardAuth(true);
    });
    connect(leaderboardPasswordEdit, &QLineEdit::returnPressed,
            leaderboardLoginButton, &QPushButton::click);
    connect(leaderboardLogoutButton, &QPushButton::clicked, this, [this] {
        leaderboardLogoutButton->setEnabled(false);
        setLeaderboardStatus(QStringLiteral("正在退出登录…"), false);
        leaderboard->logout([this](bool ok, const QString &message) {
            leaderboardLogoutButton->setEnabled(true);
            refreshLeaderboardAccount();
            if (ok)
                setLeaderboardStatus(QStringLiteral("已退出登录。"), false);
            else
                setLeaderboardStatus(QStringLiteral("本机登录已清除，服务器未确认：") + message, true);
        });
    });
    connect(leaderboardUploadButton, &QPushButton::clicked, this, [this] {
        uploadPendingScore();
    });

    refreshLeaderboardAccount();
    leaderboardPage->setVisible(false);
}

void MainWindow::refreshLeaderboardAccount()
{
    if (!leaderboardAccountLabel)
        return;
    const bool logged = leaderboard->isLoggedIn();
    leaderboardAccountLabel->setText(logged ? QStringLiteral("已登录：") + leaderboard->username()
                                             : QStringLiteral("未登录"));
    leaderboardLoginPane->setVisible(!logged);
    leaderboardLogoutButton->setVisible(logged);
    leaderboardLogoutButton->setEnabled(true);
    leaderboardLoginButton->setEnabled(true);
    leaderboardRegisterButton->setEnabled(true);
    if (logged)
        leaderboardPasswordEdit->clear();
    leaderboardUploadButton->setVisible(leaderboardUploadPending && logged);
    leaderboardUploadButton->setEnabled(leaderboardUploadPending && logged);
}

void MainWindow::setLeaderboardStatus(const QString &text, bool error)
{
    if (!leaderboardStatusLabel)
        return;
    leaderboardStatusLabel->setStyleSheet(error ? QStringLiteral("color:#ffb3c7;")
                                                : QStringLiteral("color:#fff6e8;"));
    leaderboardStatusLabel->setText(text);
}

void MainWindow::loadLeaderboard(const QString &doneMessage)
{
    if (!leaderboardTable)
        return;
    leaderboardRefreshButton->setEnabled(false);
    setLeaderboardStatus(QStringLiteral("正在加载排行榜…"), false);
    leaderboard->fetchLeaderboard(
        [this, doneMessage](bool ok, const QVector<LeaderboardEntry> &entries,
                            const QString &message) {
            leaderboardRefreshButton->setEnabled(true);
            if (!ok) {
                setLeaderboardStatus(QStringLiteral("排行榜加载失败：") + message, true);
                return;
            }
            leaderboardTable->setRowCount(entries.size());
            for (int row = 0; row < entries.size(); ++row) {
                const auto &entry = entries.at(row);
                const QStringList values{
                    QString::number(entry.rank), entry.username,
                    QString::number(entry.score),
                    entry.cleared ? QStringLiteral("通关") : QStringLiteral("失败"),
                    QString::number(entry.kills), QString::number(entry.graze),
                    leaderboardDuration(entry.durationMs), leaderboardTime(entry.submittedAt)};
                for (int column = 0; column < values.size(); ++column) {
                    auto *item = new QTableWidgetItem(values.at(column));
                    item->setTextAlignment(Qt::AlignCenter);
                    leaderboardTable->setItem(row, column, item);
                }
            }
            if (!doneMessage.isEmpty())
                setLeaderboardStatus(doneMessage, false);
            else if (entries.isEmpty())
                setLeaderboardStatus(QStringLiteral("排行榜暂无成绩，快去上传第一条吧。"), false);
            else
                setLeaderboardStatus(QStringLiteral("共 %1 条成绩").arg(entries.size()), false);
        });
}

void MainWindow::submitLeaderboardAuth(bool registering)
{
    if (!leaderboardUserEdit)
        return;
    const QString username = leaderboardUserEdit->text().trimmed();
    const QString password = leaderboardPasswordEdit->text();
    if (username.isEmpty() || password.isEmpty()) {
        setLeaderboardStatus(QStringLiteral("请填写用户名和密码"), true);
        return;
    }
    leaderboardLoginButton->setEnabled(false);
    leaderboardRegisterButton->setEnabled(false);
    setLeaderboardStatus(registering ? QStringLiteral("正在注册…") : QStringLiteral("正在登录…"), false);
    auto done = [this, registering](bool ok, const QString &message) {
        leaderboardLoginButton->setEnabled(true);
        leaderboardRegisterButton->setEnabled(true);
        if (!ok) {
            refreshLeaderboardAccount();
            setLeaderboardStatus((registering ? QStringLiteral("注册失败：") : QStringLiteral("登录失败："))
                                     + message, true);
            return;
        }
        leaderboardPasswordEdit->clear();
        refreshLeaderboardAccount();
        setLeaderboardStatus(registering ? QStringLiteral("注册成功，已登录。")
                                         : QStringLiteral("登录成功。"), false);
        if (leaderboardUploadPending)
            uploadPendingScore();
    };
    if (registering)
        leaderboard->registerAccount(username, password, done);
    else
        leaderboard->login(username, password, done);
}

void MainWindow::uploadPendingScore()
{
    if (!leaderboardUploadPending || !leaderboardPage)
        return;
    const auto &e = game->engine;
    if (e.mode != GameMode::Single) {
        setLeaderboardStatus(QStringLiteral("当前成绩不是单人模式，无法上传。"), true);
        return;
    }
    leaderboardUploadButton->setEnabled(false);
    setLeaderboardStatus(QStringLiteral("正在上传本局成绩…"), false);
    leaderboard->uploadScore(
        e.score, e.cleared, e.kills, e.graze, e.lives,
        int(qint64(e.frame) * 1000 / GameEngine::Fps),
        [this](bool ok, bool improved, int bestScore, int rank, const QString &message) {
            if (!ok) {
                refreshLeaderboardAccount();
                if (!leaderboard->isLoggedIn())
                    setLeaderboardStatus(QStringLiteral("登录已失效，请重新登录后再上传。"), true);
                else
                    setLeaderboardStatus(QStringLiteral("上传失败：") + message, true);
                return;
            }
            leaderboardUploadPending = false;
            refreshLeaderboardAccount();
            const QString text = improved
                ? QStringLiteral("上传成功：当前最高分 %1，第 %2 名。").arg(bestScore).arg(rank)
                : QStringLiteral("本次成绩未超过个人最高分 %1，第 %2 名。").arg(bestScore).arg(rank);
            loadLeaderboard(text);
        });
}

void MainWindow::uploadCurrentScore()
{
    const auto &e = game->engine;
    if (page != Result || e.mode != GameMode::Single)
        return;
    if (!leaderboard->isLoggedIn()) {
        leaderboardUploadPending = true;
        switchTo(Leaderboard);
        return;
    }
    const int score = e.score;
    const bool cleared = e.cleared;
    const int kills = e.kills;
    const int graze = e.graze;
    const int lives = e.lives;
    const int durationMs = int(qint64(e.frame) * 1000 / GameEngine::Fps);
    resultNotice = QStringLiteral("正在上传成绩…");
    resultNoticeError = false;
    menu->update();
    QPointer<MainWindow> self(this);
    leaderboard->uploadScore(score, cleared, kills, graze, lives, durationMs,
        [self](bool ok, bool improved, int bestScore, int rank, const QString &message) {
            if (!self)
                return;
            if (!ok) {
                if (!self->leaderboard->isLoggedIn()) {
                    self->leaderboardUploadPending = true;
                    self->switchTo(Leaderboard);
                } else {
                    self->resultNotice = QStringLiteral("上传失败：") + message;
                    self->resultNoticeError = true;
                    self->menu->update();
                }
                return;
            }
            self->resultNotice = improved
                ? QStringLiteral("成绩已上传：当前最高分 %1，第 %2 名。").arg(bestScore).arg(rank)
                : QStringLiteral("本次成绩未超过个人最高分 %1，第 %2 名。").arg(bestScore).arg(rank);
            self->resultNoticeError = false;
            self->menu->update();
        });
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
    if (onlineActive) {
        // 联机锁步：本地输入先送给会话，等双方这一帧的输入都到齐才推进游戏。
        while (budget >= 1000000000 && page == Playing) {
            const Input local{down(Qt::Key_Left) || down(Qt::Key_A),
                              down(Qt::Key_Right) || down(Qt::Key_D),
                              down(Qt::Key_Up) || down(Qt::Key_W),
                              down(Qt::Key_Down) || down(Qt::Key_S),
                              down(Qt::Key_Shift), bomb};
            Input playerInput, allyInput;
            quint64 tick = 0;
            if (!online->tryStep(local, &playerInput, &allyInput, &tick)) {
                // 等待对端输入时不积累补帧时间，避免恢复后突然快进。
                // 预算停在阈值之下，插值比例保持为 1，画面停在最新的逻辑步而不是倒退一步。
                budget = 1000000000 - 1;
                break;
            }
            budget -= 1000000000;
            auto &e = game->engine;
            e.step(playerInput, allyInput);
            game->onlineRtt = online->rttMsec();
            game->onlineDelay = online->inputDelayFrames();
            bomb = false;
            if (e.phase == 1 && e.phaseFrame == 0) audio.music("boss");
            for (const auto &sound : std::as_const(e.sounds)) audio.play(sound);
            if (e.finished) {
                finishGame();
                break;
            }
            // 校验间隔 30 帧：更早暴露不同步，也缩短定位问题的范围。
            if (tick % 30 == 0)
                online->sendChecksum(tick, e.stateChecksum());
        }
    } else {
        while (budget >= 1000000000 && page == Playing) {
            budget -= 1000000000;
            advance({down(Qt::Key_Left) || down(Qt::Key_A), down(Qt::Key_Right) || down(Qt::Key_D),
                     down(Qt::Key_Up) || down(Qt::Key_W), down(Qt::Key_Down) || down(Qt::Key_S),
                     down(Qt::Key_Shift), std::exchange(bomb, false)});
        }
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
    const int oldPhase = e.phase;
    Input allyInput;
    if (e.mode != GameMode::Single)
        allyInput = allyAI.next(e);
    e.step(input, allyInput);
    if (e.phase == 1 && e.phaseFrame == 0) audio.music("boss");
    if (e.phase != oldPhase && e.phase > 0)
        allyEvent(AllyEvent::BossPhase);
    if (!lowHealthAnnounced && (e.lives <= 1
        || (e.ally.active && e.ally.durability <= 1))) {
        lowHealthAnnounced = true;
        allyEvent(AllyEvent::LowHealth);
    } else if (e.lives > 1 && (!e.ally.active || e.ally.durability > 1)) {
        lowHealthAnnounced = false;
    }
    for (const auto &sound : std::as_const(e.sounds)) audio.play(sound);
    if (e.finished) finishGame();
}

// 本地规则在这里切换高层计划并显示台词；之后接入 LLM 时只在同一入口替换计划来源。
void MainWindow::allyEvent(AllyEvent event)
{
    auto &e = game->engine;
    if (e.mode != GameMode::DuoLocal && e.mode != GameMode::DuoLLM)
        return;
    const AllyPlan plan = e.mode == GameMode::DuoLLM
        ? llm->decide(e, event) : allyAI.decide(e, event);
    allyAI.setPlan(plan);
    if (!plan.line.isEmpty()) {
        e.allyLine = plan.line;
        e.allyLineFrames = 4 * GameEngine::Fps;
    }
}

// 只有 Playing 可以结算。写入后立即切页，后续定时器无法再写入这一局。
void MainWindow::finishGame()
{
    const auto &e = game->engine;
    if (page != Playing || !e.finished) return;
    const bool onlineGame = e.mode == GameMode::DuoOnline;
    newBest = false;
    resultNotice.clear();
    resultNoticeError = false;
    leaderboardUploadPending = false;
    if (onlineGame) {
        onlineActive = false;
    } else {
        allyEvent(AllyEvent::Finish);
        newBest = e.score > stats.highScore;
        if (db.insert({e.score, int(qint64(e.frame) * 1000 / GameEngine::Fps), e.cleared,
                       e.kills, e.graze, e.lives, 3 - e.bombs})) {
            stats = db.stats();
            warning = db.error();
        } else {
            newBest = false;
            warning = "本局战绩未保存  ·  " + db.error();
        }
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
    if (page == Playing && event->type() == QEvent::ActivationChange && !isActiveWindow()) {
        if (onlineActive) {
            // 联机不能暂停，否则两端会不同步；失去焦点时只松开按键，让游戏继续进行。
            held.clear();
            bomb = false;
        } else {
            switchTo(Paused);
        }
    }
}

// 关闭窗口时若对局还在进行，先通知对端再退出。
void MainWindow::closeEvent(QCloseEvent *event)
{
    if (onlineActive) {
        onlineActive = false;
        online->abort();
    }
    QMainWindow::closeEvent(event);
}

// 忽略系统重复按键，连续移动和连射由每帧读取的集合驱动。
void MainWindow::keyPressEvent(QKeyEvent *event)
{
    const int key = event->key();
    if (event->isAutoRepeat() && (page == Playing || key == Qt::Key_Escape ||
        key == Qt::Key_Z || key == Qt::Key_Return || key == Qt::Key_Enter)) return;
    if (key == Qt::Key_Escape) {
        if (page == Playing && onlineActive)
            return;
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
        if (page == Settings && cursor < 5) activate(dir);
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
