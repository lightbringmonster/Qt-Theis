#include "LLMAI.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

namespace {
QByteArray innerJson(const QString &content)
{
    const int start = content.indexOf('{');
    const int end = content.lastIndexOf('}');
    if (start < 0 || end <= start)
        return {};
    return content.mid(start, end - start + 1).toUtf8();
}

bool parseStyle(const QString &text, AllyPlan::Style *out)
{
    if (text == "balanced") *out = AllyPlan::Style::Balanced;
    else if (text == "aggressive") *out = AllyPlan::Style::Aggressive;
    else if (text == "cautious") *out = AllyPlan::Style::Cautious;
    else return false;
    return true;
}

bool parsePriority(const QString &text, AllyPlan::Focus *out)
{
    if (text == "attack") *out = AllyPlan::Focus::Attack;
    else if (text == "evade") *out = AllyPlan::Focus::Evade;
    else if (text == "guard") *out = AllyPlan::Focus::Guard;
    else return false;
    return true;
}

bool qwenModel(const QString &model)
{
    return model.trimmed().startsWith("qwen", Qt::CaseInsensitive);
}

void addQwenOptions(QJsonObject &body, const QString &model)
{
    if (qwenModel(model))
        body.insert("enable_thinking", false);
}

QNetworkRequest chatRequest(const LLMConfig &config)
{
    QNetworkRequest request{QUrl(config.endpoint)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QByteArray("application/json"));
    request.setRawHeader("Authorization", QByteArray("Bearer ") + config.apiKey.toUtf8());
    request.setRawHeader("User-Agent", "LunarPhantasm/1.0");
    return request;
}

QString httpErrorText(int status, const QByteArray &body)
{
    switch (status) {
    case 400:
        return QStringLiteral("请求被拒绝（HTTP 400），请检查模型名和请求参数。");
    case 401:
        return QStringLiteral("鉴权失败（HTTP 401），请检查 API Key 是否正确。");
    case 403:
        if (body.contains("AllocationQuota.FreeTierOnly") || body.contains("FreeTierOnly"))
            return QStringLiteral("免费额度已用完或已启用“用完即停”（HTTP 403）。");
        return QStringLiteral("请求被拒绝（HTTP 403），请检查额度、权限或业务空间设置。");
    case 404:
        return QStringLiteral("接口地址不存在（HTTP 404），请确认 Endpoint 是完整的 /chat/completions 地址。");
    case 429:
        return QStringLiteral("请求过于频繁（HTTP 429），请稍后重试。");
    default:
        return QStringLiteral("请求失败（HTTP %1）。").arg(status);
    }
}
}

LLMAI::LLMAI(QObject *parent) : QObject(parent)
{
    timeout_.setSingleShot(true);
    connect(&timeout_, &QTimer::timeout, this, &LLMAI::onTimeout);
}

void LLMAI::configure(const LLMConfig &config)
{
    if (config.endpoint != config_.endpoint || config.model != config_.model
        || config.apiKey != config_.apiKey)
        cancel();
    config_ = config;
}

bool LLMAI::configured() const
{
    const QUrl endpoint(config_.endpoint);
    return config_.complete() && endpoint.isValid() && !endpoint.isEmpty()
        && !endpoint.scheme().isEmpty();
}

// 立即返回本地规则的结果，网络只在事件上启动，不进入每帧循环。
AllyPlan LLMAI::decide(const GameEngine &engine, AllyEvent event)
{
    const AllyPlan fallback = local_.decide(engine, event);
    if (engine.mode == GameMode::DuoLLM && configured() && !busy_)
        startRequest(engine, event);
    return fallback;
}

void LLMAI::startRequest(const GameEngine &engine, AllyEvent event)
{
    if (busy_ || !configured())
        return;
    lastRequestBody_ = requestBody(engine, event);
    reply_ = network_.post(chatRequest(config_), lastRequestBody_);
    busy_ = true;
    ++requestCount_;
    timeout_.start(RequestTimeoutMs);
    connect(reply_, &QNetworkReply::finished, this, &LLMAI::onReplyFinished);
}

QByteArray LLMAI::requestBody(const GameEngine &engine, AllyEvent event) const
{
    const QString styleName = local_.plan().style == AllyPlan::Style::Aggressive
        ? QStringLiteral("aggressive")
        : local_.plan().style == AllyPlan::Style::Cautious
        ? QStringLiteral("cautious") : QStringLiteral("balanced");
    const QString priorityName = local_.plan().focus == AllyPlan::Focus::Evade
        ? QStringLiteral("evade")
        : local_.plan().focus == AllyPlan::Focus::Guard
        ? QStringLiteral("guard") : QStringLiteral("attack");
    const QString system = QStringLiteral(
        "你是弹幕射击游戏《幻月谭》中玩家友机的战术模块。只返回一个 JSON 对象，不要 Markdown、不要解释。"
        "格式：{\"style\":\"balanced|aggressive|cautious\",\"priority\":\"attack|evade|guard\","
        "\"line\":\"一句不超过30个汉字的台词\"}。style 是整体风格，priority 是当前优先战术，"
        "line 是给玩家的一句简短配合台词。你不能改变游戏规则、数值或坐标，也不能声称已经执行了操作。");
    const QString situation = QStringLiteral(
        "事件=%1；阶段=%2；首领血量=%3%；玩家生命=%4；友机耐久=%5/%6；敌机=%7；敌弹=%8；已通关=%9；"
        "当前风格=%10；当前优先=%11")
        .arg(LocalRuleAI::eventName(event))
        .arg(engine.phase)
        .arg(engine.phase ? qRound(100.0 * engine.bossHp / GameEngine::BossLife) : 0)
        .arg(engine.lives)
        .arg(engine.ally.active ? engine.ally.durability : 0)
        .arg(engine.allySettings.durability)
        .arg(engine.enemies.size())
        .arg(engine.bullets.size())
        .arg(engine.cleared ? QStringLiteral("是") : QStringLiteral("否"))
        .arg(styleName)
        .arg(priorityName);
    QJsonObject systemMessage;
    systemMessage.insert("role", "system");
    systemMessage.insert("content", system);
    QJsonObject userMessage;
    userMessage.insert("role", "user");
    userMessage.insert("content", situation);
    QJsonObject body;
    body.insert("model", config_.model);
    body.insert("messages", QJsonArray{systemMessage, userMessage});
    body.insert("temperature", 0.7);
    body.insert("max_tokens", 160);
    body.insert("stream", false);
    // 千问默认关闭思考，避免思考内容占满短输出并拖慢 4 秒窗口。
    addQwenOptions(body, config_.model);
    return QJsonDocument(body).toJson(QJsonDocument::Compact);
}

void LLMAI::onReplyFinished()
{
    QNetworkReply *reply = reply_;
    if (!reply)
        return;
    reply_ = nullptr;
    timeout_.stop();
    busy_ = false;
    const QByteArray body = reply->readAll();
    const auto networkError = reply->error();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    reply->deleteLater();
    if (networkError != QNetworkReply::NoError || status < 200 || status >= 300)
        return;
    AllyPlan plan;
    if (parseResponse(body, &plan))
        emit planReady(plan);
}

void LLMAI::onTimeout()
{
    if (!reply_)
        return;
    cancel();
}

void LLMAI::cancel()
{
    timeout_.stop();
    if (reply_) {
        QNetworkReply *reply = reply_;
        reply_ = nullptr;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    busy_ = false;
}

bool LLMAI::parseResponse(const QByteArray &body, AllyPlan *plan)
{
    if (!plan)
        return false;
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(body, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return false;
    const QJsonArray choices = document.object().value("choices").toArray();
    if (choices.isEmpty())
        return false;
    const QString content = choices.first().toObject().value("message").toObject()
        .value("content").toString();
    if (content.isEmpty())
        return false;
    const QJsonDocument inner = QJsonDocument::fromJson(innerJson(content), &error);
    if (error.error != QJsonParseError::NoError || !inner.isObject())
        return false;
    const QJsonObject object = inner.object();
    AllyPlan result;
    if (!parseStyle(object.value("style").toString().trimmed().toLower(), &result.style)
        || !parsePriority(object.value("priority").toString().trimmed().toLower(), &result.focus))
        return false;
    QString line = object.value("line").toString().trimmed();
    line.replace('\n', ' ');
    if (line.isEmpty())
        return false;
    result.line = line.left(60);
    *plan = result;
    return true;
}

LLMProbe::LLMProbe(QObject *parent) : QObject(parent)
{
    timeout_.setSingleShot(true);
    connect(&timeout_, &QTimer::timeout, this, &LLMProbe::onTimeout);
}

LLMProbe::~LLMProbe()
{
    cancel();
}

bool LLMProbe::start(const LLMConfig &config)
{
    if (busy_ || !config.complete())
        return false;
    const QUrl url(config.endpoint);
    if (!url.isValid() || (url.scheme() != "http" && url.scheme() != "https"))
        return false;
    QJsonObject systemMessage;
    systemMessage.insert("role", "system");
    systemMessage.insert("content", QStringLiteral(
        "这是一次连接测试。只返回一个 JSON 对象，不要 Markdown 或解释，"
        "格式：{\"style\":\"balanced\",\"priority\":\"attack\",\"line\":\"连接测试成功\"}。"));
    QJsonObject userMessage;
    userMessage.insert("role", "user");
    userMessage.insert("content", QStringLiteral("请返回连接测试结果。"));
    QJsonObject body;
    body.insert("model", config.model);
    body.insert("messages", QJsonArray{systemMessage, userMessage});
    body.insert("temperature", 0);
    body.insert("max_tokens", 80);
    body.insert("stream", false);
    addQwenOptions(body, config.model);
    reply_ = network_.post(chatRequest(config),
                           QJsonDocument(body).toJson(QJsonDocument::Compact));
    busy_ = true;
    timeout_.start(LLMAI::RequestTimeoutMs);
    connect(reply_, &QNetworkReply::finished, this, &LLMProbe::onReplyFinished);
    return true;
}

void LLMProbe::cancel()
{
    timeout_.stop();
    if (reply_) {
        QNetworkReply *reply = reply_;
        reply_ = nullptr;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    busy_ = false;
}

void LLMProbe::onReplyFinished()
{
    QNetworkReply *reply = reply_;
    if (!reply)
        return;
    reply_ = nullptr;
    timeout_.stop();
    busy_ = false;
    const QByteArray body = reply->readAll();
    const auto networkError = reply->error();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QString errorString = reply->errorString();
    reply->deleteLater();
    if (status >= 200 && status < 300) {
        AllyPlan plan;
        if (LLMAI::parseResponse(body, &plan))
            emit finished(true, QStringLiteral("连接成功，模型回复：") + plan.line);
        else
            emit finished(false, QStringLiteral("已连通，但返回内容不是约定的 JSON 或缺少字段。"));
        return;
    }
    if (status > 0) {
        emit finished(false, httpErrorText(status, body));
        return;
    }
    emit finished(false, QStringLiteral("网络错误：")
        + (networkError == QNetworkReply::NoError ? QStringLiteral("未知错误") : errorString));
}

void LLMProbe::onTimeout()
{
    if (!reply_)
        return;
    QNetworkReply *reply = reply_;
    reply_ = nullptr;
    busy_ = false;
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
    emit finished(false, QStringLiteral("请求超时（%1 秒），请检查网络、Endpoint 或模型响应速度。")
        .arg(LLMAI::RequestTimeoutMs / 1000.0));
}
