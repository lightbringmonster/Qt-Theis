#include "LeaderboardClient.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSettings>
#include <QUrlQuery>
#include <utility>

namespace {
constexpr auto DefaultLeaderboardUrl = "http://49.233.184.2:19001";

using JsonCallback = std::function<void(bool ok, int status, const QJsonObject &object,
                                        const QString &message)>;

QUrl normalizedBaseUrl(const QUrl &input)
{
    QUrl url = input;
    if (url.scheme().isEmpty())
        url = QUrl(QStringLiteral("http://") + input.toString());
    if (!url.isValid() || url.host().isEmpty()
        || (url.scheme() != QStringLiteral("http") && url.scheme() != QStringLiteral("https")))
        return {};
    QString path = url.path();
    while (path.endsWith('/'))
        path.chop(1);
    url.setPath(path);
    url.setQuery(QString());
    url.setFragment(QString());
    return url;
}

void sendJson(QNetworkAccessManager *manager, const QUrl &url, bool post,
              const QJsonObject &body, const QString &token, JsonCallback done)
{
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Accept", "application/json");
    request.setTransferTimeout(8000);
    if (!token.isEmpty())
        request.setRawHeader("Authorization", QByteArray("Bearer ") + token.toUtf8());
    QNetworkReply *reply = post
        ? manager->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact))
        : manager->get(request);
    QObject::connect(reply, &QNetworkReply::finished, manager, [reply, done] {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QJsonObject object = QJsonDocument::fromJson(reply->readAll()).object();
        const bool httpOk = status >= 200 && status < 300;
        const bool ok = reply->error() == QNetworkReply::NoError && httpOk;
        QString message = object.value(QStringLiteral("error")).toString();
        if (!ok && message.isEmpty()) {
            if (status == 0)
                message = QStringLiteral("无法连接排行榜服务器");
            else if (status == 401)
                message = QStringLiteral("登录已失效，请重新登录");
            else
                message = reply->errorString();
        }
        if (done)
            done(ok, status, object, message);
        reply->deleteLater();
    });
}
}

LeaderboardClient::LeaderboardClient(QSettings *prefs, QObject *parent)
    : QObject(parent), prefs(prefs), network(new QNetworkAccessManager(this))
{
    QString urlText = qEnvironmentVariable("LUNAR_LEADERBOARD_URL").trimmed();
    if (urlText.isEmpty() && this->prefs)
        urlText = this->prefs->value(QStringLiteral("leaderboardUrl")).toString().trimmed();
    if (urlText.isEmpty())
        urlText = QString::fromLatin1(DefaultLeaderboardUrl);
    baseUrl_ = normalizedBaseUrl(QUrl(urlText));
    if (baseUrl_.isEmpty())
        baseUrl_ = normalizedBaseUrl(QUrl(QString::fromLatin1(DefaultLeaderboardUrl)));
    if (this->prefs) {
        token_ = this->prefs->value(QStringLiteral("leaderboardToken")).toString();
        username_ = this->prefs->value(QStringLiteral("leaderboardUsername")).toString();
    }
}

QUrl LeaderboardClient::setBaseUrl(const QUrl &url)
{
    const QUrl normalized = normalizedBaseUrl(url);
    if (!normalized.isEmpty()) {
        baseUrl_ = normalized;
        if (prefs) {
            prefs->setValue(QStringLiteral("leaderboardUrl"), baseUrl_.toString());
            prefs->sync();
        }
    }
    return baseUrl_;
}

QUrl LeaderboardClient::endpointUrl(const QString &path) const
{
    QUrl url = baseUrl_;
    url.setPath(baseUrl_.path() + path);
    url.setQuery(QString());
    url.setFragment(QString());
    return url;
}

void LeaderboardClient::saveSession()
{
    if (!prefs)
        return;
    prefs->setValue(QStringLiteral("leaderboardToken"), token_);
    prefs->setValue(QStringLiteral("leaderboardUsername"), username_);
    prefs->sync();
}

void LeaderboardClient::clearSession()
{
    token_.clear();
    username_.clear();
    if (prefs) {
        prefs->remove(QStringLiteral("leaderboardToken"));
        prefs->remove(QStringLiteral("leaderboardUsername"));
        prefs->sync();
    }
}

void LeaderboardClient::registerAccount(const QString &username, const QString &password,
                                        AuthCallback done)
{
    if (!done)
        return;
    QJsonObject body;
    body.insert(QStringLiteral("username"), username.trimmed());
    body.insert(QStringLiteral("password"), password);
    sendJson(network, endpointUrl(QStringLiteral("/api/register")), true, body, QString(),
             [this, done](bool ok, int, const QJsonObject &object, const QString &message) {
        if (!ok) {
            done(false, message);
            return;
        }
        const QString token = object.value(QStringLiteral("token")).toString();
        const QString name = object.value(QStringLiteral("username")).toString();
        if (token.isEmpty() || name.isEmpty()) {
            done(false, QStringLiteral("服务器响应异常"));
            return;
        }
        username_ = name;
        token_ = token;
        saveSession();
        done(true, QString());
    });
}

void LeaderboardClient::login(const QString &username, const QString &password, AuthCallback done)
{
    if (!done)
        return;
    QJsonObject body;
    body.insert(QStringLiteral("username"), username.trimmed());
    body.insert(QStringLiteral("password"), password);
    sendJson(network, endpointUrl(QStringLiteral("/api/login")), true, body, QString(),
             [this, done](bool ok, int, const QJsonObject &object, const QString &message) {
        if (!ok) {
            done(false, message);
            return;
        }
        const QString token = object.value(QStringLiteral("token")).toString();
        const QString name = object.value(QStringLiteral("username")).toString();
        if (token.isEmpty() || name.isEmpty()) {
            done(false, QStringLiteral("服务器响应异常"));
            return;
        }
        username_ = name;
        token_ = token;
        saveSession();
        done(true, QString());
    });
}

void LeaderboardClient::logout(AuthCallback done)
{
    if (!done)
        return;
    sendJson(network, endpointUrl(QStringLiteral("/api/logout")), true, QJsonObject{}, token_,
             [this, done](bool ok, int, const QJsonObject &, const QString &message) {
        clearSession();
        done(ok, ok ? QString() : message);
    });
}

void LeaderboardClient::validateSession(AuthCallback done)
{
    if (!done)
        return;
    if (token_.isEmpty()) {
        done(false, QStringLiteral("尚未登录"));
        return;
    }
    sendJson(network, endpointUrl(QStringLiteral("/api/me")), false, QJsonObject{}, token_,
             [this, done](bool ok, int status, const QJsonObject &object, const QString &message) {
        if (ok) {
            const QString name = object.value(QStringLiteral("username")).toString();
            if (!name.isEmpty())
                username_ = name;
            saveSession();
            done(true, QString());
            return;
        }
        if (status == 401)
            clearSession();
        done(false, message);
    });
}

void LeaderboardClient::fetchLeaderboard(BoardCallback done, int limit)
{
    if (!done)
        return;
    QUrl url = endpointUrl(QStringLiteral("/api/leaderboard"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("limit"), QString::number(qBound(1, limit, 100)));
    url.setQuery(query);
    sendJson(network, url, false, QJsonObject{}, QString(),
             [done](bool ok, int, const QJsonObject &object, const QString &message) {
        if (!ok) {
            done(false, {}, message);
            return;
        }
        QVector<LeaderboardEntry> entries;
        const QJsonArray array = object.value(QStringLiteral("entries")).toArray();
        entries.reserve(array.size());
        for (const QJsonValue &value : array) {
            const QJsonObject row = value.toObject();
            LeaderboardEntry entry;
            entry.rank = row.value(QStringLiteral("rank")).toInt();
            entry.username = row.value(QStringLiteral("username")).toString();
            entry.score = row.value(QStringLiteral("score")).toInt();
            entry.cleared = row.value(QStringLiteral("cleared")).toBool();
            entry.kills = row.value(QStringLiteral("kills")).toInt();
            entry.graze = row.value(QStringLiteral("graze")).toInt();
            entry.durationMs = row.value(QStringLiteral("durationMs")).toInt();
            entry.submittedAt = row.value(QStringLiteral("submittedAt")).toString();
            entries.append(entry);
        }
        done(true, entries, QString());
    });
}

void LeaderboardClient::uploadScore(int score, bool cleared, int kills, int graze, int lives,
                                    int durationMs, UploadCallback done)
{
    if (!done)
        return;
    if (token_.isEmpty()) {
        done(false, false, 0, 0, QStringLiteral("请先登录排行榜账号"));
        return;
    }
    QJsonObject body;
    body.insert(QStringLiteral("mode"), QStringLiteral("single"));
    body.insert(QStringLiteral("score"), score);
    body.insert(QStringLiteral("cleared"), cleared);
    body.insert(QStringLiteral("kills"), kills);
    body.insert(QStringLiteral("graze"), graze);
    body.insert(QStringLiteral("lives"), lives);
    body.insert(QStringLiteral("durationMs"), durationMs);
    sendJson(network, endpointUrl(QStringLiteral("/api/scores")), true, body, token_,
             [this, done](bool ok, int status, const QJsonObject &object, const QString &message) {
        if (status == 401)
            clearSession();
        if (!ok) {
            done(false, false, 0, 0, message);
            return;
        }
        const bool improved = object.value(QStringLiteral("improved")).toBool();
        const int bestScore = object.value(QStringLiteral("bestScore")).toInt();
        const int rank = object.value(QStringLiteral("rank")).toInt();
        const QString text = object.value(QStringLiteral("message")).toString();
        done(true, improved, bestScore, rank, text);
    });
}
