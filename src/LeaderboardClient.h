#pragma once

#include <QObject>
#include <QString>
#include <QUrl>
#include <QVector>
#include <functional>

class QNetworkAccessManager;
class QSettings;

struct LeaderboardEntry {
    int rank = 0;
    QString username;
    int score = 0;
    bool cleared = false;
    int kills = 0;
    int graze = 0;
    int durationMs = 0;
    QString submittedAt;
};

// 排行榜 HTTP 客户端。回调都在主线程触发；登录令牌只保存在本机 QSettings 中。
class LeaderboardClient : public QObject {
public:
    using AuthCallback = std::function<void(bool ok, const QString &message)>;
    using BoardCallback = std::function<void(bool ok, const QVector<LeaderboardEntry> &entries,
                                              const QString &message)>;
    using UploadCallback = std::function<void(bool ok, bool improved, int bestScore, int rank,
                                              const QString &message)>;

    explicit LeaderboardClient(QSettings *prefs, QObject *parent = nullptr);

    QUrl baseUrl() const { return baseUrl_; }
    bool isLoggedIn() const { return !token_.isEmpty(); }
    QString username() const { return username_; }
    QUrl setBaseUrl(const QUrl &url);

    void registerAccount(const QString &username, const QString &password, AuthCallback done);
    void login(const QString &username, const QString &password, AuthCallback done);
    void logout(AuthCallback done);
    void validateSession(AuthCallback done);
    void fetchLeaderboard(BoardCallback done, int limit = 50);
    void uploadScore(int score, bool cleared, int kills, int graze, int lives,
                     int durationMs, UploadCallback done);

private:
    QUrl endpointUrl(const QString &path) const;
    void saveSession();
    void clearSession();

    QSettings *prefs = nullptr;
    QNetworkAccessManager *network = nullptr;
    QUrl baseUrl_;
    QString token_;
    QString username_;
};
