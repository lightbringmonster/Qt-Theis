#pragma once

#include "GameEngine.h"
#include <QElapsedTimer>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUdpSocket>

// 房主传给玩家的开局参数。inputDelay 是两台电脑提前交换的帧数。
struct OnlineConfig {
    int allyDurability = 3;
    int allyRespawnSeconds = 5;
    int inputDelay = 4;
};

// 双人合作联机：局域网由房主监听，服务器联机由轻量中继按房间号配对。
// 配对后的游戏同步采用确定性锁步：只交换每帧按键，两端各自运行 GameEngine。
class OnlineSession : public QObject {
    Q_OBJECT
public:
    explicit OnlineSession(QObject *parent = nullptr);
    ~OnlineSession() override;

    // 局域网发现端口：房主在此监听探测并发出宣告，加入方在此收集宣告。
    static constexpr quint16 DiscoveryPort = 19010;

    // port 传 0 表示监听任意可用端口；roomName 随宣告广播给加入方。
    // discoveryPort/beaconPort 仅测试中使用，默认都是 DiscoveryPort。
    bool hostLan(quint16 port, const OnlineConfig &config, const QString &roomName = QString(),
                 quint16 discoveryPort = DiscoveryPort, quint16 beaconPort = DiscoveryPort);    bool joinLan(const QString &host, quint16 port, const QString &roomCode);
    bool hostServer(const QString &host, quint16 port, const OnlineConfig &config);
    bool joinServer(const QString &host, quint16 port, const QString &roomCode);

    // 加入方：绑定发现端口收集房间宣告（含手输 IP 的探测回复）。
    void startDiscovery(quint16 discoveryPort = DiscoveryPort);
    void stopDiscovery();
    // 只知道房主 IP（或列表尚未出现）时：发 probe，收到宣告后按其中的端口与房间号加入。
    bool joinLanByProbe(const QString &host, quint16 discoveryPort = DiscoveryPort,
                        int timeoutMs = 3000);

    void begin();
    void abort();
    bool isRunning() const { return state_ == State::Running; }
    bool isActive() const { return state_ != State::Idle; }
    bool isHost() const { return isHost_; }
    quint16 listeningPort() const { return server_.serverPort(); }
    QString roomCode() const { return roomCode_; }

    // desync.log 的写入目录（应用数据目录），由 MainWindow 注入。
    void setDataDirectory(const QString &path) { dataDirectory_ = path; }

    // 对局中最近 10 次往返时延的平均值（毫秒）；尚无样本时返回 -1。
    int rttMsec() const;
    // 本端当前的输入延迟（帧）。发送方按对端报告的余量在 2–10 帧间自适应。
    int inputDelayFrames() const { return config_.inputDelay; }

    // 构建标识“协议版本/提交短哈希/编译器-架构”，握手时两端必须一致。
    static QString buildIdentity();

    // 只有在两端下一帧的输入都到齐时才返回 true，并给出这一帧的两个玩家输入。
    bool tryStep(const Input &localSample, Input *playerInput, Input *allyInput, quint64 *tick);
    void sendChecksum(quint64 tick, quint64 checksum);

    // 只在测试中使用：替换本端构建标识，验证构建不一致时拒绝配对。
    void setTestBuild(const QString &build) { buildOverride_ = build; }
    // 只在测试中使用：缩短静默判定时限，或丢弃本端发送以模拟对端失联。
    void setTestSilentTimeout(int msec) { silentTimeoutMs_ = msec; }
    void setTestMute(bool muted) { muted_ = muted; }
    // 只在测试中使用：把本端所有发送延迟指定毫秒，模拟单向网络耗时（不真的等待网络）。
    void setTestSendDelay(int msec) { testSendDelayMs_ = msec; }
    // 只在测试中使用：缩短余量报告间隔。
    void setTestSlackInterval(int msec) { slackIntervalMs_ = msec; }
    // 只在测试中使用：注入一条对端发来的余量报告，直接验证延迟调整规则。
    void sendTestSlack(int frames);

signals:
    void statusChanged(const QString &status);
    void roomCreated(const QString &roomCode);
    // 房间宣告出现或超时（key 为“来源 IP:TCP 端口”，同一房间只会出现一行）。
    void roomFound(const QString &key, const QString &address, quint16 port,
                   const QString &name, const QString &code);
    void roomExpired(const QString &key);
    void matched(const OnlineConfig &config, bool isHost);
    void desync(quint64 tick);
    void peerLeft();
    void error(const QString &message);

private:
    enum class State {
        Idle, Connecting, Relay, Listening, WaitHello, WaitStart, WaitReady, Matched, Running
    };
    enum class Role { LanHost, LanGuest, ServerHost, ServerGuest };

    // 等待握手的连接：收到合法 hello 前不占用房间，超时或校验失败只断开自己。
    struct PendingPeer {
        QPointer<QTcpSocket> socket;
        QByteArray buffer;
        QTimer *timeout = nullptr;
    };

    // 收集到的局域网房间；key 为“来源 IP:TCP 端口”。
    struct DiscoveredRoom {
        QString name;
        QString code;
        quint16 port = 0;
        qint64 lastSeenMs = 0;
    };

    void resetConnection();
    void fail(const QString &message);
    void setStatus(const QString &text);
    QString build() const;
    void attachSocket(QTcpSocket *socket, bool outgoing);
    void onNewConnection();
    void readHandshake(QTcpSocket *peer);
    void acceptHandshake(QTcpSocket *peer);
    void rejectHandshake(QTcpSocket *peer, const QString &message);
    void dropHandshake(QTcpSocket *peer);
    void onConnected();
    void onReadyRead();
    void onSocketError();
    void onSocketDisconnected();
    void processLine(const QByteArray &line);
    void processRelayLine(const QString &line);
    void processPeerMessage(const QJsonObject &object);
    void sendJson(const QJsonObject &object);
    void sendText(const QByteArray &line);
    void sendHello();
    void sendStart();
    void sendInput(quint64 tick, const Input &input);
    void sendBye();
    void onHeartbeat();
    void handleHello(const QJsonObject &object, QTcpSocket *peer);
    void handleStart(const QJsonObject &object);
    void handleReady(const QJsonObject &object);
    void handleInput(const QJsonObject &object);
    void handleChecksum(const QJsonObject &object);
    void handlePing(const QJsonObject &object);
    void handlePong(const QJsonObject &object);
    void handleSlack(const QJsonObject &object);
    void handleDesync(const QJsonObject &object);
    void failDesync(quint64 tick, quint64 localHash, quint64 remoteHash);
    void writeDesyncLog(quint64 tick, const QString &localHash, const QString &remoteHash);
    void onSlackReport();
    void flushDelayedSends();
    // 局域网发现：宣告、探测与房间余量回收。
    void readDiscovery();
    void sendBeacon();
    void sendProbe();
    void pruneRooms();
    static int encodeInput(const Input &input);
    static Input decodeInput(int bits);

    Role role_ = Role::LanHost;
    State state_ = State::Idle;
    // 静默判定时限：连续这么久没有对端消息视为断开。
    static constexpr qint64 PeerSilentTimeoutMs = 10000;
    // 自适应延迟的边界与报告间隔。
    static constexpr int MinInputDelay = 2;
    static constexpr int MaxInputDelay = 10;
    static constexpr qint64 SlackIntervalMs = 2000;
    static constexpr qint64 NoSlackSample = 0x7FFFFFFFFFFFFFFFLL;
    bool isHost_ = false;
    OnlineConfig config_;
    QString roomCode_;
    QString buildOverride_;
    QString dataDirectory_;
    QString peerBuild_;
    QTcpServer server_;
    QPointer<QTcpSocket> socket_;
    QByteArray readBuffer_;
    QList<PendingPeer> handshakes_;
    QMap<quint64, Input> localInputs_;
    QMap<quint64, Input> remoteInputs_;
    QMap<quint64, quint64> localChecksums_;
    QMap<quint64, quint64> remoteChecksums_;
    quint64 nextTick_ = 0;
    // 心跳与断线检测：只统计对局中收到的对端消息。
    QElapsedTimer clock_;
    QTimer heartbeat_;
    QList<qint64> rttSamples_;
    qint64 lastPeerMessageMs_ = 0;
    qint64 silentTimeoutMs_ = PeerSilentTimeoutMs;
    bool muted_ = false;
    // 自适应输入延迟：延迟由发送方决定，按对端报告的到达余量在 2–10 帧间调整。
    QTimer slackTimer_;
    QSet<quint64> waitedTicks_;
    QMap<quint64, qint64> arriveMs_;
    quint64 warmupTicks_ = 0;
    qint64 minSlackMs_ = NoSlackSample;
    bool waitedAny_ = false;
    qint64 slackIntervalMs_ = SlackIntervalMs;
    qint64 testSendDelayMs_ = 0;
    int pendingDelay_ = 0;
    struct DelayedLine { QByteArray line; qint64 dueMs; };
    QList<DelayedLine> delayedSends_;
    // 局域网发现：房主广播宣告并应答探测；加入方收集宣告并按余量清理。
    QUdpSocket discovery_;
    QTimer beaconTimer_;
    QTimer pruneTimer_;
    QTimer probeTimer_;
    QTimer probeTimeout_;
    QMap<QString, DiscoveredRoom> rooms_;
    QHostAddress probeTarget_;
    quint16 probePort_ = DiscoveryPort;
    quint16 beaconPort_ = DiscoveryPort;
    QString roomName_;
    bool probing_ = false;
};
