#pragma once

#include "GameEngine.h"
#include <QElapsedTimer>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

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

    bool hostLan(quint16 port, const OnlineConfig &config);
    bool joinLan(const QString &host, quint16 port, const QString &roomCode);
    bool hostServer(const QString &host, quint16 port, const OnlineConfig &config);
    bool joinServer(const QString &host, quint16 port, const QString &roomCode);

    void begin();
    void abort();
    bool isRunning() const { return state_ == State::Running; }
    bool isActive() const { return state_ != State::Idle; }
    bool isHost() const { return isHost_; }
    quint16 listeningPort() const { return server_.serverPort(); }

    // 对局中最近 10 次往返时延的平均值（毫秒）；尚无样本时返回 -1。
    int rttMsec() const;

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

signals:
    void statusChanged(const QString &status);
    void roomCreated(const QString &roomCode);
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
    static int encodeInput(const Input &input);
    static Input decodeInput(int bits);

    Role role_ = Role::LanHost;
    State state_ = State::Idle;
    // 静默判定时限：连续这么久没有对端消息视为断开。
    static constexpr qint64 PeerSilentTimeoutMs = 10000;
    bool isHost_ = false;
    OnlineConfig config_;
    QString roomCode_;
    QString buildOverride_;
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
};
