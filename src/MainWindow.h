#pragma once
#include "AllyAI.h"
#include "AudioManager.h"
#include "DatabaseManager.h"
#include "GameWidget.h"
#include "LeaderboardClient.h"
#include "OnlineSession.h"
#include <QElapsedTimer>
#include <QMainWindow>
#include <QSet>
#include <QSettings>
#include <QSqlQueryModel>
#include <QTimer>

class QSlider;
class QStackedWidget;
class QTableView;
class QCloseEvent;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;
class LLMAI;

// SQL 返回的整数保持原义。展示层单独处理时长、状态与高分配色。
class RecordModel : public QSqlQueryModel {
public:
    int best = 0;
    QVariant data(const QModelIndex &index, int role) const override;
};

// 窗口集中管理页面、输入和时间，数据库只在一局正式结束时写入一次。
class MainWindow : public QMainWindow {
public:
    explicit MainWindow(const QString &dataDir);
protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void changeEvent(QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    friend class UiTest;
    enum Page { Home, Playing, Paused, Settings, Records, About, Result, Network, Leaderboard };
    Page page = Home, backPage = Home;
    QStackedWidget *stack;
    QWidget *menu;
    GameWidget *game;
    QTableView *table;
    QSlider *sliders[2];
    QPixmap art, frozen;
    QTimer pulse;
    QElapsedTimer elapsed, animation, selection, ambience, fpsClock;
    qint64 budget = 0;
    int paints = 0, cursor = 0, previous = -1;
    QSet<int> held;
    bool bomb = false, newBest = false;
    QSettings prefs;
    GameMode gameMode = GameMode::Single;
    int allyDurability = 3, allyRespawnSeconds = 5;
    bool lowHealthAnnounced = false;
    LocalRuleAI allyAI;
    LLMAI *llm = nullptr;
    OnlineSession *online = nullptr;
    LeaderboardClient *leaderboard = nullptr;
    bool onlineActive = false;
    QWidget *networkPage = nullptr;
    QLabel *networkStatus = nullptr;
    QTableWidget *networkRooms = nullptr;
    QWidget *leaderboardPage = nullptr;
    QWidget *leaderboardLoginPane = nullptr;
    QLineEdit *leaderboardUserEdit = nullptr;
    QLineEdit *leaderboardPasswordEdit = nullptr;
    QPushButton *leaderboardLoginButton = nullptr;
    QPushButton *leaderboardRegisterButton = nullptr;
    QPushButton *leaderboardLogoutButton = nullptr;
    QPushButton *leaderboardRefreshButton = nullptr;
    QPushButton *leaderboardUploadButton = nullptr;
    QLabel *leaderboardAccountLabel = nullptr;
    QLabel *leaderboardStatusLabel = nullptr;
    QTableWidget *leaderboardTable = nullptr;
    QString resultNotice;
    bool resultNoticeError = false;
    bool leaderboardUploadPending = false;
    AudioManager audio;
    DatabaseManager db;
    RecordModel model;
    GameStats stats;
    QString warning;
    int filter = -1;
    bool byScore = false, descending = true;

    void switchTo(Page next);
    void startGame();
    void startOnlineGame(const OnlineConfig &config);
    void uploadCurrentScore();
    void buildNetworkPage();
    void buildLeaderboardPage();
    void setNetworkStatus(const QString &text, bool error = false);
    void refreshLeaderboardAccount();
    void setLeaderboardStatus(const QString &text, bool error = false);
    void loadLeaderboard(const QString &doneMessage = QString());
    void submitLeaderboardAuth(bool registering);
    void uploadPendingScore();
    void tick();
    void advance(const Input &input);
    void finishGame();
    void allyEvent(AllyEvent event);
    void applySettings(bool fullscreen);
    void configureAI();
    QString aiConfigStatus() const;
    void refreshRecords();
    void select(int item);
    void activate(int direction = 0);
    void back();
    int itemCount() const;
    QRectF itemRect(int i) const;
    QTransform layoutTransform() const;
    void placeControls();
    void paintHome(QPainter &p);
    void paintMenu();
    // 描边文字按设备分辨率缓存成贴图；窗口缩放或文字变化时才重建。
    // GameWidget::Glyph 的菜单版：文本路径的 addText+双层描边每帧重算太贵。
    struct Glyph { QPixmap pix; QPointF anchor; QString text; QColor ink; QFont font; double stroke = 0; };
    Glyph &outlinedText(QPainter &p, const QString &text, const QFont &font,
                        const QColor &ink, double stroke);
    QHash<QString, Glyph> menuGlyphs;
};
