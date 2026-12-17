#include "LLMAI.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

namespace {
QByteArray response(const QString &content)
{
    QJsonObject message;
    message.insert("role", "assistant");
    message.insert("content", content);
    QJsonObject choice;
    choice.insert("message", message);
    QJsonObject root;
    root.insert("choices", QJsonArray{choice});
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}
}

// 不访问真实模型服务：只测试响应解析、无配置回退和本地连接失败后的降级。
class LLMTest : public QObject {
    Q_OBJECT
private slots:
    void parseResponse()
    {
        AllyPlan plan;
        const QByteArray valid = response(
            QStringLiteral("{\"style\":\"cautious\",\"priority\":\"evade\",\"line\":\"先避开这一波。\"}"));
        QVERIFY(LLMAI::parseResponse(valid, &plan));
        QCOMPARE(plan.style, AllyPlan::Style::Cautious);
        QCOMPARE(plan.focus, AllyPlan::Focus::Evade);
        QCOMPARE(plan.line, QStringLiteral("先避开这一波。"));

        const QByteArray fenced = response(
            QStringLiteral("```json\n{\"style\":\"aggressive\",\"priority\":\"guard\",\"line\":\"我来掩护。\"}\n```"));
        QVERIFY(LLMAI::parseResponse(fenced, &plan));
        QCOMPARE(plan.style, AllyPlan::Style::Aggressive);
        QCOMPARE(plan.focus, AllyPlan::Focus::Guard);

        const QByteArray badStyle = response(
            QStringLiteral("{\"style\":\"reckless\",\"priority\":\"attack\",\"line\":\"x\"}"));
        QVERIFY(!LLMAI::parseResponse(badStyle, &plan));
        const QByteArray badPriority = response(
            QStringLiteral("{\"style\":\"balanced\",\"priority\":\"heal\",\"line\":\"x\"}"));
        QVERIFY(!LLMAI::parseResponse(badPriority, &plan));
        const QByteArray emptyLine = response(
            QStringLiteral("{\"style\":\"balanced\",\"priority\":\"attack\",\"line\":\"\"}"));
        QVERIFY(!LLMAI::parseResponse(emptyLine, &plan));
        QVERIFY(!LLMAI::parseResponse("not json", &plan));
    }

    void fallbackWithoutConfig()
    {
        GameEngine engine;
        engine.mode = GameMode::DuoLLM;
        engine.reset();
        LLMAI ai;
        QVERIFY(!ai.configured());
        const AllyPlan plan = ai.decide(engine, AllyEvent::LowHealth);
        QVERIFY(!plan.line.isEmpty());
        QCOMPARE(plan.focus, AllyPlan::Focus::Guard);
        QCOMPARE(ai.requestCount(), 0);
        QVERIFY(!ai.busy());

        LLMConfig partial;
        partial.endpoint = QStringLiteral("http://127.0.0.1:1/chat/completions");
        partial.model = QStringLiteral("test");
        ai.configure(partial);
        QVERIFY(!ai.configured());
        ai.decide(engine, AllyEvent::Start);
        QCOMPARE(ai.requestCount(), 0);
    }

    void failedRequestStaysSilent()
    {
        GameEngine engine;
        engine.mode = GameMode::DuoLLM;
        engine.reset();
        LLMAI ai;
        LLMConfig config;
        config.endpoint = QStringLiteral("http://127.0.0.1:1/chat/completions");
        config.model = QStringLiteral("qwen3.7-plus");
        config.apiKey = QStringLiteral("test");
        ai.configure(config);
        QVERIFY(ai.configured());
        int received = 0;
        connect(&ai, &LLMAI::planReady, &ai, [&received](const AllyPlan &) { ++received; });
        const AllyPlan plan = ai.decide(engine, AllyEvent::Start);
        QVERIFY(!plan.line.isEmpty());
        QCOMPARE(ai.requestCount(), 1);
        QVERIFY(ai.lastRequestBody().contains("\"enable_thinking\":false"));
        QVERIFY(ai.lastRequestBody().contains("\"model\":\"qwen3.7-plus\""));
        QTRY_VERIFY_WITH_TIMEOUT(!ai.busy(), LLMAI::RequestTimeoutMs + 1500);
        QCOMPARE(received, 0);
    }

    void probeFailure()
    {
        LLMProbe probe;
        LLMConfig incomplete;
        QVERIFY(!probe.start(incomplete));
        QVERIFY(!probe.busy());

        bool done = false, success = true;
        QString message;
        connect(&probe, &LLMProbe::finished, &probe, [&](bool ok, const QString &text) {
            done = true;
            success = ok;
            message = text;
        });
        LLMConfig config;
        config.endpoint = QStringLiteral("http://127.0.0.1:1/chat/completions");
        config.model = QStringLiteral("qwen3.7-plus");
        config.apiKey = QStringLiteral("test");
        QVERIFY(probe.start(config));
        QVERIFY(probe.busy());
        QTRY_VERIFY_WITH_TIMEOUT(done, LLMAI::RequestTimeoutMs + 1500);
        QVERIFY(!success);
        QVERIFY(!message.isEmpty());
        QVERIFY(!probe.busy());
    }
};

QTEST_GUILESS_MAIN(LLMTest)
#include "LLMTest.moc"
