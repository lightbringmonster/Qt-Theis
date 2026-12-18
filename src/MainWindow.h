#pragma once
#include "AudioManager.h"
#include "DatabaseManager.h"
#include "GameWidget.h"
#include <QElapsedTimer>
#include <QMainWindow>
#include <QSet>
#include <QSettings>
#include <QSqlQueryModel>
#include <QTimer>

class QSlider;
class QStackedWidget;
class QTableView;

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

private:
    friend class UiTest;
    enum Page { Home, Playing, Paused, Settings, Records, About, Result };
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
    AudioManager audio;
    DatabaseManager db;
    RecordModel model;
    GameStats stats;
    QString warning;
    int filter = -1;
    bool byScore = false, descending = true;

    void switchTo(Page next);
    void startGame();
    void tick();
    void advance(const Input &input);
    void finishGame();
    void applySettings(bool fullscreen);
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
};
