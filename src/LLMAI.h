#pragma once

#include "AllyAI.h"
#include <QByteArray>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QTimer>

class QNetworkReply;

// 只存本地或环境变量，不写入源码、仓库与日志。
struct LLMConfig {
    QString endpoint, model, apiKey;
    bool complete() const
    {
        return !endpoint.trimmed().isEmpty() && !model.trimmed().isEmpty()
            && !apiKey.trimmed().isEmpty();
    }
};

// 低频高层战术 AI：decide() 立即回退到本地计划，同时异步请求 OpenAI 兼容接口。
// 只有返回合法 JSON 时才发出 planReady；超时、断网、HTTP 错误与解析失败都静默回退。
class LLMAI : public QObject, public AllyDecision {
    Q_OBJECT
public:
    explicit LLMAI(QObject *parent = nullptr);
    AllyPlan decide(const GameEngine &engine, AllyEvent event) override;
    void configure(const LLMConfig &config);
    void cancel();
    bool configured() const;
    bool busy() const { return busy_; }
    int requestCount() const { return requestCount_; }
    QByteArray lastRequestBody() const { return lastRequestBody_; }
    static bool parseResponse(const QByteArray &body, AllyPlan *plan);
    static constexpr int RequestTimeoutMs = 4000;

signals:
    void planReady(const AllyPlan &plan);

private:
    void startRequest(const GameEngine &engine, AllyEvent event);
    QByteArray requestBody(const GameEngine &engine, AllyEvent event) const;
    void onReplyFinished();
    void onTimeout();

    LLMConfig config_;
    QNetworkAccessManager network_;
    QPointer<QNetworkReply> reply_;
    QTimer timeout_;
    LocalRuleAI local_;
    bool busy_ = false;
    int requestCount_ = 0;
    QByteArray lastRequestBody_;
};

// 设置页“测试连接”使用的小请求：用当前填写的配置发一次最小调用，
// 成功时校验返回 JSON 的约定字段；失败时给出可直接排查的中文原因。
class LLMProbe : public QObject {
    Q_OBJECT
public:
    explicit LLMProbe(QObject *parent = nullptr);
    ~LLMProbe() override;
    bool start(const LLMConfig &config);
    void cancel();
    bool busy() const { return busy_; }

signals:
    void finished(bool success, const QString &message);

private:
    void onReplyFinished();
    void onTimeout();

    QNetworkAccessManager network_;
    QPointer<QNetworkReply> reply_;
    QTimer timeout_;
    bool busy_ = false;
};
