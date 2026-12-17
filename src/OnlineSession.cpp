#include "OnlineSession.h"

#include <QDateTime>
#include <QFile>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QNetworkInterface>
#include <QRandomGenerator>
#include <QTextStream>

#include <algorithm>

namespace {
constexpr int ProtocolVersion = 2;
// 自适应输入延迟的初始值：局域网 2 帧，服务器 4 帧。
constexpr int LanInputDelay = 2;
constexpr int ServerInputDelay = 4;
constexpr int MaxLineBytes = 64 * 1024;
// 房主最多同时保留 4 个等待握手的连接，超时或校验失败只断开自己。
constexpr int MaxHandshakes = 4;
constexpr int HandshakeTimeoutMs = 5000;
// 心跳周期与静默判定：进入对局后每秒一次 ping。
constexpr int HeartbeatIntervalMs = 1000;
// 保留最近 10 次 ping 的往返时延。
constexpr int RttSampleCount = 10;
// 局域网发现：每 500 ms 一次宣告与探测，2 秒不见宣告的房间从列表移除。
constexpr int BeaconIntervalMs = 500;
constexpr qint64 RoomExpiryMs = 2000;
constexpr int ProbeIntervalMs = 500;
constexpr int ProbeTimeoutMs = 3000;

#ifndef LUNAR_BUILD_COMMIT
#define LUNAR_BUILD_COMMIT "unknown"
#endif
#ifndef LUNAR_BUILD_CCARCH
#define LUNAR_BUILD_CCARCH "unknown"
#endif
}

OnlineSession::OnlineSession(QObject *parent) : QObject(parent)
{
    clock_.start();
    connect(&server_, &QTcpServer::newConnection, this, &OnlineSession::onNewConnection);
    connect(&heartbeat_, &QTimer::timeout, this, &OnlineSession::onHeartbeat);
    connect(&discovery_, &QUdpSocket::readyRead, this, &OnlineSession::readDiscovery);
    connect(&beaconTimer_, &QTimer::timeout, this, &OnlineSession::sendBeacon);
    connect(&pruneTimer_, &QTimer::timeout, this, &OnlineSession::pruneRooms);
    connect(&probeTimer_, &QTimer::timeout, this, &OnlineSession::sendProbe);
    connect(&slackTimer_, &QTimer::timeout, this, &OnlineSession::onSlackReport);
    connect(&probeTimeout_, &QTimer::timeout, this, [this] {
        if (!probing_)
            return;
        probing_ = false;
        probeTimer_.stop();
        probeTimeout_.stop();
        emit error(QStringLiteral("未发现房间，请确认房主已创建房间，并且防火墙已放行本程序"));
    });
}

OnlineSession::~OnlineSession()
{
    resetConnection();
}

void OnlineSession::resetConnection()
{
    state_ = State::Idle;
    heartbeat_.stop();
    slackTimer_.stop();
    stopDiscovery();
    server_.close();
    while (server_.hasPendingConnections()) {
        if (auto *pending = server_.nextPendingConnection())
            pending->deleteLater();
    }
    for (const PendingPeer &peer : std::as_const(handshakes_)) {
        if (peer.timeout)
            peer.timeout->stop();
        if (peer.socket) {
            peer.socket->abort();
            peer.socket->deleteLater();
        }
    }
    handshakes_.clear();
    if (socket_) {
        QTcpSocket *socket = socket_;
        socket_ = nullptr;
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
    }
    readBuffer_.clear();
    localInputs_.clear();
    remoteInputs_.clear();
    localChecksums_.clear();
    remoteChecksums_.clear();
    rttSamples_.clear();
    waitedTicks_.clear();
    arriveMs_.clear();
    delayedSends_.clear();
    lastPeerMessageMs_ = 0;
    minSlackMs_ = NoSlackSample;
    waitedAny_ = false;
    warmupTicks_ = 0;
    pendingDelay_ = 0;
    nextTick_ = 0;
}

void OnlineSession::fail(const QString &message)
{
    if (state_ == State::Idle)
        return;
    resetConnection();
    emit error(message);
}

void OnlineSession::setStatus(const QString &text)
{
    emit statusChanged(text);
}

// 构建标识在 CMake 配置阶段写入，同一份源码用不同编译器会得到不同结果。
QString OnlineSession::buildIdentity()
{
    return QStringLiteral("%1/%2/%3")
        .arg(ProtocolVersion)
        .arg(QString::fromLatin1(LUNAR_BUILD_COMMIT), QString::fromLatin1(LUNAR_BUILD_CCARCH));
}

QString OnlineSession::build() const
{
    return buildOverride_.isEmpty() ? buildIdentity() : buildOverride_;
}

// 主动退出先给对端发一条 bye，再优雅关闭连接，保证提示能在 2 秒内到达。
void OnlineSession::abort()
{
    if (socket_ && (state_ == State::Running || state_ == State::Matched)
        && socket_->state() == QAbstractSocket::ConnectedState) {
        // 先取走指针并撤掉本会话的接收器：对端可能已关闭，
        // 写数据或 flush 时 Qt 会同步发出错误/断开，不能让它们重入改写会话状态。
        QTcpSocket *socket = socket_;
        socket_ = nullptr;
        socket->disconnect(this);
        QJsonObject bye;
        bye.insert("type", "bye");
        socket->write(QJsonDocument(bye).toJson(QJsonDocument::Compact) + '\n');
        socket->flush();
        connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
        socket->disconnectFromHost();
    }
    resetConnection();
}

int OnlineSession::rttMsec() const
{
    if (rttSamples_.isEmpty())
        return -1;
    qint64 total = 0;
    for (qint64 sample : rttSamples_)
        total += sample;
    return int(total / rttSamples_.size());
}

// 局域网房主：TCP 端口任意可用，房间号和实际端口随 UDP 宣告广播出去。
bool OnlineSession::hostLan(quint16 port, const OnlineConfig &config, const QString &roomName,
                            quint16 discoveryPort, quint16 beaconPort)
{
    resetConnection();
    role_ = Role::LanHost;
    isHost_ = true;
    config_ = config;
    config_.allyDurability = qBound(1, config_.allyDurability, 9);
    config_.allyRespawnSeconds = qBound(1, config_.allyRespawnSeconds, 10);
    config_.inputDelay = LanInputDelay;
    roomName_ = roomName.trimmed().isEmpty() ? QStringLiteral("玩家1") : roomName.trimmed();
    roomCode_ = QString::number(QRandomGenerator::global()->bounded(100000, 1000000));
    beaconPort_ = beaconPort;
    if (!server_.listen(QHostAddress::AnyIPv4, port)) {
        const QString reason = server_.errorString();
        resetConnection();
        emit error(QStringLiteral("无法监听局域网端口：") + reason);
        return false;
    }
    // 绑定发现端口应答探测；失败不致命，只是房间不再自动可见。
    if (!discovery_.bind(QHostAddress::AnyIPv4, discoveryPort,
                         QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
        resetConnection();
        emit error(QStringLiteral("无法监听局域网发现端口：") + discovery_.errorString());
        return false;
    }
    state_ = State::Listening;
    beaconTimer_.start(BeaconIntervalMs);
    sendBeacon();
    emit roomCreated(roomCode_);
    setStatus(QStringLiteral("房间号 %1，等待玩家2加入…").arg(roomCode_));
    return true;
}

bool OnlineSession::joinLan(const QString &host, quint16 port, const QString &roomCode)
{
    resetConnection();
    role_ = Role::LanGuest;
    isHost_ = false;
    roomCode_ = roomCode.trimmed();
    if (roomCode_.isEmpty()) {
        emit error(QStringLiteral("请输入房间号"));
        return false;
    }
    auto *socket = new QTcpSocket(this);
    socket_ = socket;
    attachSocket(socket, true);
    state_ = State::Connecting;
    setStatus(QStringLiteral("正在连接房主…"));
    socket->connectToHost(host.trimmed(), port);
    return true;
}

bool OnlineSession::hostServer(const QString &host, quint16 port, const OnlineConfig &config)
{
    resetConnection();
    role_ = Role::ServerHost;
    isHost_ = true;
    config_ = config;
    config_.allyDurability = qBound(1, config_.allyDurability, 9);
    config_.allyRespawnSeconds = qBound(1, config_.allyRespawnSeconds, 10);
    config_.inputDelay = ServerInputDelay;
    auto *socket = new QTcpSocket(this);
    socket_ = socket;
    attachSocket(socket, true);
    state_ = State::Connecting;
    setStatus(QStringLiteral("正在连接联机服务器…"));
    socket->connectToHost(host.trimmed(), port);
    return true;
}

bool OnlineSession::joinServer(const QString &host, quint16 port, const QString &roomCode)
{
    resetConnection();
    role_ = Role::ServerGuest;
    isHost_ = false;
    roomCode_ = roomCode.trimmed();
    if (roomCode_.isEmpty()) {
        emit error(QStringLiteral("请输入房间号"));
        return false;
    }
    auto *socket = new QTcpSocket(this);
    socket_ = socket;
    attachSocket(socket, true);
    state_ = State::Connecting;
    setStatus(QStringLiteral("正在连接联机服务器…"));
    socket->connectToHost(host.trimmed(), port);
    return true;
}

void OnlineSession::attachSocket(QTcpSocket *socket, bool outgoing)
{
    socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    connect(socket, &QTcpSocket::readyRead, this, &OnlineSession::onReadyRead);
    connect(socket, &QAbstractSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
        onSocketError();
    });
    connect(socket, &QTcpSocket::disconnected, this, &OnlineSession::onSocketDisconnected);
    if (outgoing)
        connect(socket, &QTcpSocket::connected, this, &OnlineSession::onConnected);
}

// 新连接先进入等待握手的列表：只有收到合法 hello 才占用房间，
// 超时、发错消息或校验失败都只断开该连接，监听继续保持。
void OnlineSession::onNewConnection()
{
    if (state_ != State::Listening)
        return;
    QTcpSocket *peer = server_.nextPendingConnection();
    if (!peer)
        return;
    if (handshakes_.size() >= MaxHandshakes) {
        peer->abort();
        peer->deleteLater();
        return;
    }
    peer->setParent(this);
    PendingPeer pending;
    pending.socket = peer;
    connect(peer, &QTcpSocket::readyRead, this, [this, peer] { readHandshake(peer); });
    connect(peer, &QTcpSocket::disconnected, this, [this, peer] { dropHandshake(peer); });
    connect(peer, &QAbstractSocket::errorOccurred, this, [this, peer] { dropHandshake(peer); });
    pending.timeout = new QTimer(peer);
    pending.timeout->setSingleShot(true);
    connect(pending.timeout, &QTimer::timeout, this, [this, peer] { dropHandshake(peer); });
    pending.timeout->start(HandshakeTimeoutMs);
    handshakes_.append(pending);
    setStatus(QStringLiteral("玩家2已连接，等待握手…"));
    if (peer->bytesAvailable() > 0)
        readHandshake(peer);
}

void OnlineSession::readHandshake(QTcpSocket *peer)
{
    const auto entry = std::find_if(handshakes_.begin(), handshakes_.end(),
                                    [peer](const PendingPeer &pending) {
        return pending.socket == peer;
    });
    if (entry == handshakes_.end())
        return;
    entry->buffer += peer->readAll();
    while (entry->socket) {
        const int newline = entry->buffer.indexOf('\n');
        if (newline < 0)
            return;
        QByteArray line = entry->buffer.left(newline);
        entry->buffer.remove(0, newline + 1);
        if (line.endsWith('\r'))
            line.chop(1);
        if (line.isEmpty())
            continue;
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(line, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()
            || document.object().value("type").toString() != QStringLiteral("hello")) {
            dropHandshake(peer);
            return;
        }
        // 握手消息只处理一条：之后该连接要么转正为对局连接，要么被断开。
        handleHello(document.object(), peer);
        return;
    }
}

// 房间号、协议版本和构建标识都一致才占用房间；其余连接被断开，监听保持。
void OnlineSession::acceptHandshake(QTcpSocket *peer)
{
    server_.close();
    QList<QTcpSocket *> rejected;
    QTimer *promotedTimer = nullptr;
    QByteArray buffered;
    for (const PendingPeer &pending : std::as_const(handshakes_)) {
        if (!pending.socket)
            continue;
        if (pending.socket == peer) {
            promotedTimer = pending.timeout;
            buffered = pending.buffer;
        } else {
            if (pending.timeout)
                pending.timeout->stop();
            rejected.append(pending.socket);
        }
    }
    handshakes_.clear();
    for (QTcpSocket *other : rejected) {
        other->abort();
        other->deleteLater();
    }
    if (promotedTimer)
        promotedTimer->stop();
    // 房间已被占用：停止宣告并关闭发现端口，后来的探测不再有回应。
    stopDiscovery();
    socket_ = peer;
    attachSocket(peer, false);
    readBuffer_ = buffered;
    state_ = State::WaitReady;
    setStatus(QStringLiteral("玩家2已通过房间号校验，等待准备…"));
    sendStart();
    if (readBuffer_.contains('\n'))
        onReadyRead();
}

void OnlineSession::dropHandshake(QTcpSocket *peer)
{
    const auto entry = std::find_if(handshakes_.begin(), handshakes_.end(),
                                    [peer](const PendingPeer &pending) {
        return pending.socket == peer;
    });
    if (entry == handshakes_.end())
        return;
    if (entry->timeout)
        entry->timeout->stop();
    handshakes_.erase(entry);
    if (peer)
        peer->deleteLater();
}

// 带错误提示的拒绝：先写完再优雅关闭，否则对端可能只看到“连接已断开”。
void OnlineSession::rejectHandshake(QTcpSocket *peer, const QString &message)
{
    const auto entry = std::find_if(handshakes_.begin(), handshakes_.end(),
                                    [peer](const PendingPeer &pending) {
        return pending.socket == peer;
    });
    if (entry != handshakes_.end()) {
        if (entry->timeout)
            entry->timeout->stop();
        handshakes_.erase(entry);
    }
    if (!peer)
        return;
    QJsonObject reply;
    reply.insert("type", "error");
    reply.insert("message", message);
    peer->write(QJsonDocument(reply).toJson(QJsonDocument::Compact) + '\n');
    peer->flush();
    connect(peer, &QTcpSocket::disconnected, peer, &QTcpSocket::deleteLater);
    peer->disconnectFromHost();
}

void OnlineSession::onConnected()
{
    if (role_ == Role::LanGuest) {
        state_ = State::WaitStart;
        setStatus(QStringLiteral("已连接房主，正在进行握手…"));
        sendHello();
    } else if (role_ == Role::ServerHost) {
        state_ = State::Relay;
        setStatus(QStringLiteral("已连接服务器，正在创建房间…"));
        sendText("CREATE\n");
    } else if (role_ == Role::ServerGuest) {
        state_ = State::Relay;
        setStatus(QStringLiteral("已连接服务器，正在加入房间…"));
        sendText(QByteArray("JOIN ") + roomCode_.toUtf8() + "\n");
    }
}

void OnlineSession::onSocketError()
{
    if (state_ == State::Idle || !socket_)
        return;
    fail(QStringLiteral("网络错误：") + socket_->errorString());
}

void OnlineSession::onSocketDisconnected()
{
    if (state_ != State::Idle)
        fail(QStringLiteral("连接已断开"));
}

void OnlineSession::onReadyRead()
{
    if (!socket_)
        return;
    readBuffer_ += socket_->readAll();
    while (socket_) {
        const int newline = readBuffer_.indexOf('\n');
        if (newline < 0)
            break;
        QByteArray line = readBuffer_.left(newline);
        readBuffer_.remove(0, newline + 1);
        if (line.endsWith('\r'))
            line.chop(1);
        if (line.isEmpty())
            continue;
        processLine(line);
    }
    if (socket_ && readBuffer_.size() > MaxLineBytes)
        fail(QStringLiteral("收到的网络消息过长"));
}

void OnlineSession::processLine(const QByteArray &line)
{
    if (state_ == State::Relay
        && (role_ == Role::ServerHost || role_ == Role::ServerGuest)) {
        processRelayLine(QString::fromUtf8(line).trimmed());
        return;
    }
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(line, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        fail(QStringLiteral("收到无法解析的联机消息"));
        return;
    }
    processPeerMessage(document.object());
}

void OnlineSession::processRelayLine(const QString &line)
{
    if (line.startsWith(QStringLiteral("CREATED "))) {
        if (!isHost_ || role_ != Role::ServerHost) {
            fail(QStringLiteral("服务器返回了意外的房间信息"));
            return;
        }
        roomCode_ = line.mid(8).trimmed();
        if (roomCode_.isEmpty()) {
            fail(QStringLiteral("服务器没有返回房间号"));
            return;
        }
        emit roomCreated(roomCode_);
        setStatus(QStringLiteral("房间已创建，房间号 %1，等待玩家2加入…").arg(roomCode_));
    } else if (line == QStringLiteral("PAIRED")) {
        if (role_ == Role::ServerHost) {
            state_ = State::WaitHello;
            setStatus(QStringLiteral("玩家2已配对，正在握手…"));
        } else if (role_ == Role::ServerGuest) {
            state_ = State::WaitStart;
            setStatus(QStringLiteral("已与房主配对，正在进行握手…"));
            sendHello();
        } else {
            fail(QStringLiteral("服务器返回了意外的配对消息"));
        }
    } else if (line.startsWith(QStringLiteral("ERROR "))) {
        fail(QStringLiteral("联机服务器：") + line.mid(6).trimmed());
    } else {
        fail(QStringLiteral("联机服务器返回了无法识别的消息"));
    }
}

void OnlineSession::sendText(const QByteArray &line)
{
    if (socket_ && !muted_) {
        if (testSendDelayMs_ > 0) {
            delayedSends_.append({line, clock_.elapsed() + testSendDelayMs_});
            QTimer::singleShot(int(testSendDelayMs_) + 5, this, &OnlineSession::flushDelayedSends);
        } else {
            socket_->write(line);
        }
    }
}

void OnlineSession::sendJson(const QJsonObject &object)
{
    sendText(QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n');
}

void OnlineSession::sendHello()
{
    QJsonObject object;
    object.insert("type", "hello");
    object.insert("version", ProtocolVersion);
    object.insert("code", roomCode_);
    object.insert("build", build());
    sendJson(object);
}

void OnlineSession::sendStart()
{
    QJsonObject object;
    object.insert("type", "start");
    object.insert("version", ProtocolVersion);
    object.insert("code", roomCode_);
    object.insert("build", build());
    object.insert("allyDurability", config_.allyDurability);
    object.insert("allyRespawnSeconds", config_.allyRespawnSeconds);
    object.insert("inputDelay", config_.inputDelay);
    sendJson(object);
}

void OnlineSession::sendInput(quint64 tick, const Input &input)
{
    QJsonObject object;
    object.insert("type", "input");
    object.insert("tick", int(tick));
    object.insert("bits", encodeInput(input));
    sendJson(object);
}

void OnlineSession::processPeerMessage(const QJsonObject &object)
{
    // 静默判定统计对局中收到的任何对端消息：输入、校验、pong 都算。
    if (state_ == State::Running)
        lastPeerMessageMs_ = clock_.elapsed();
    const QString type = object.value("type").toString();
    if (type == QStringLiteral("error")) {
        fail(object.value("message").toString(QStringLiteral("联机出错")));
    } else if (type == QStringLiteral("bye")
               && (state_ == State::Running || state_ == State::Matched)) {
        resetConnection();
        emit peerLeft();
    } else if (type == QStringLiteral("ping") && state_ == State::Running) {
        handlePing(object);
    } else if (type == QStringLiteral("pong") && state_ == State::Running) {
        handlePong(object);
    } else if (type == QStringLiteral("slack") && state_ == State::Running) {
        handleSlack(object);
    } else if (type == QStringLiteral("desync")
               && (state_ == State::Running || state_ == State::Matched)) {
        handleDesync(object);
    } else if (type == QStringLiteral("hello") && isHost_ && state_ == State::WaitHello) {
        // 中继配对后的握手直接走对局连接；局域网的等待握手在 readHandshake 单独处理。
        handleHello(object, socket_);
    } else if (type == QStringLiteral("start") && !isHost_ && state_ == State::WaitStart) {
        handleStart(object);
    } else if (type == QStringLiteral("ready") && isHost_ && state_ == State::WaitReady) {
        handleReady(object);
    } else if (type == QStringLiteral("input")
               && (state_ == State::Matched || state_ == State::Running)) {
        handleInput(object);
    } else if (type == QStringLiteral("checksum")
               && (state_ == State::Matched || state_ == State::Running)) {
        handleChecksum(object);
    } else if (type == QStringLiteral("finish")
               && (state_ == State::Matched || state_ == State::Running)) {
        // 对局结束只表示不再产生新的输入；现有输入会继续处理，用于追上最后一帧。
    } else {
        fail(QStringLiteral("收到意外的联机消息"));
    }
}

void OnlineSession::handleHello(const QJsonObject &object, QTcpSocket *peer)
{
    const int version = object.value("version").toInt(-1);
    const QString code = object.value("code").toString();
    peerBuild_ = object.value("build").toString();
    QString problem;
    if (version != ProtocolVersion)
        problem = QStringLiteral("双方版本不一致，请更新到同一版本");
    else if (code != roomCode_)
        problem = QStringLiteral("房间号不一致");
    else if (object.value("build").toString() != build())
        problem = QStringLiteral("双方游戏版本不一致，请更新到同一版本");
    if (!problem.isEmpty()) {
        if (role_ == Role::LanHost && peer != socket_) {
            // 局域网房间继续监听，只拒绝这一条连接。
            rejectHandshake(peer, problem);
        } else {
            fail(problem);
        }
        return;
    }
    if (role_ == Role::LanHost && peer != socket_) {
        acceptHandshake(peer);
        return;
    }
    state_ = State::WaitReady;
    setStatus(QStringLiteral("玩家2已通过房间号校验，等待准备…"));
    sendStart();
}

void OnlineSession::handleStart(const QJsonObject &object)
{
    const int version = object.value("version").toInt(-1);
    const QString code = object.value("code").toString();
    const QString peerBuild = object.value("build").toString();
    const int durability = object.value("allyDurability").toInt(0);
    const int respawn = object.value("allyRespawnSeconds").toInt(0);
    const int delay = object.value("inputDelay").toInt(0);
    peerBuild_ = peerBuild;
    if (version != ProtocolVersion) {
        fail(QStringLiteral("双方版本不一致，请更新到同一版本"));
        return;
    }
    if (code != roomCode_) {
        fail(QStringLiteral("房间号不一致"));
        return;
    }
    if (peerBuild != build()) {
        fail(QStringLiteral("双方游戏版本不一致，请更新到同一版本"));
        return;
    }
    if (durability < 1 || durability > 9 || respawn < 1 || respawn > 10
        || delay < 1 || delay > 30) {
        fail(QStringLiteral("房主发送的开局参数不合法"));
        return;
    }
    config_.allyDurability = durability;
    config_.allyRespawnSeconds = respawn;
    // 延迟由各端自己决定：加入方按自己的网络类型取初始值。
    config_.inputDelay = role_ == Role::LanGuest ? LanInputDelay : ServerInputDelay;
    state_ = State::Matched;
    // 已经加入房间：不再收集宣告。
    stopDiscovery();
    setStatus(QStringLiteral("已配对，正在进入对局…"));
    emit matched(config_, false);
}

void OnlineSession::handleReady(const QJsonObject &object)
{
    if (object.value("version").toInt(-1) != ProtocolVersion) {
        fail(QStringLiteral("玩家2的协议版本不一致"));
        return;
    }
    state_ = State::Matched;
    setStatus(QStringLiteral("玩家2已准备，正在进入对局…"));
    emit matched(config_, true);
}

void OnlineSession::handleInput(const QJsonObject &object)
{
    const int tick = object.value("tick").toInt(-1);
    const int bits = object.value("bits").toInt(-1);
    if (tick < 0 || bits < 0 || bits >= 64) {
        fail(QStringLiteral("收到无效的输入消息"));
        return;
    }
    const quint64 t = quint64(tick);
    if ((state_ == State::Running && t < nextTick_) || (state_ == State::Matched && t < nextTick_))
        return;
    if (remoteInputs_.contains(t))
        return;
    // 到达时刻用于计算余量：对端据此调整它的发送延迟。
    arriveMs_.insert(t, clock_.elapsed());
    remoteInputs_.insert(t, decodeInput(bits));
}

void OnlineSession::handleChecksum(const QJsonObject &object)
{
    const int tick = object.value("tick").toInt(-1);
    bool ok = false;
    const quint64 remote = object.value("hash").toString().toULongLong(&ok, 16);
    if (tick < 0 || !ok) {
        fail(QStringLiteral("收到无效的状态校验消息"));
        return;
    }
    const quint64 t = quint64(tick);
    remoteChecksums_.insert(t, remote);
    const auto local = localChecksums_.find(t);
    if (local != localChecksums_.end()) {
        const quint64 localHash = local.value();
        localChecksums_.erase(local);
        remoteChecksums_.remove(t);
        if (localHash != remote)
            failDesync(t, localHash, remote);
    }
}

void OnlineSession::begin()
{
    if (state_ != State::Matched)
        return;
    if (!isHost_) {
        QJsonObject ready;
        ready.insert("type", "ready");
        ready.insert("version", ProtocolVersion);
        sendJson(ready);
    }
    state_ = State::Running;
    localInputs_.clear();
    localChecksums_.clear();
    remoteChecksums_.clear();
    nextTick_ = 0;
    for (int i = 0; i < config_.inputDelay; ++i) {
        const quint64 tick = quint64(i);
        localInputs_.insert(tick, Input{});
        sendInput(tick, Input{});
    }
    lastPeerMessageMs_ = clock_.elapsed();
    heartbeat_.start(HeartbeatIntervalMs);
    minSlackMs_ = NoSlackSample;
    waitedAny_ = false;
    pendingDelay_ = 0;
    // 开局预发的 d 帧不属于流水线余量，不参与自适应统计。
    warmupTicks_ = quint64(config_.inputDelay);
    slackTimer_.start(int(slackIntervalMs_));
    setStatus(QStringLiteral("对局开始"));
}

// 确定性锁步推进一帧。本端按键发往第 t+d 帧（d 为本端延迟，发送方自行决定），
// 缺对端输入时返回 false 并把这一帧记为“等待过”，供余量报告使用。
bool OnlineSession::tryStep(const Input &localSample, Input *playerInput,
                            Input *allyInput, quint64 *tick)
{
    if (state_ != State::Running || !playerInput || !allyInput || !tick)
        return false;
    const quint64 t = nextTick_;
    if (!localInputs_.contains(t) || !remoteInputs_.contains(t)) {
        if (t >= warmupTicks_) {
            waitedTicks_.insert(t);
            waitedAny_ = true;
        }
        return false;
    }
    const Input local = localInputs_.take(t);
    const Input remote = remoteInputs_.take(t);
    if (isHost_) {
        *playerInput = local;
        *allyInput = remote;
    } else {
        *playerInput = remote;
        *allyInput = local;
    }
    *tick = t;
    ++nextTick_;

    // 新延迟在帧边界生效：把 t+1 到 t+新d 中尚无输入的帧补发当前按键，保证对端不会缺输入。
    // 已排定的帧（延迟调小后仍要用的旧样本）不能覆盖，否则两端会用到不同的输入。
    if (pendingDelay_ > 0 && pendingDelay_ != config_.inputDelay) {
        config_.inputDelay = pendingDelay_;
        pendingDelay_ = 0;
    }
    for (int fill = 1; fill <= config_.inputDelay; ++fill) {
        const quint64 future = t + quint64(fill);
        if (localInputs_.contains(future))
            continue;
        localInputs_.insert(future, localSample);
        sendInput(future, localSample);
    }

    // 余量 = 实际推进时刻 − 对端输入到达时刻；等待过的帧记 0。
    // 开局预发的帧不计入：它们的到达时刻不属于流水线节奏。
    if (t >= warmupTicks_) {
        qint64 slack = 0;
        if (!waitedTicks_.contains(t)) {
            const auto arrive = arriveMs_.constFind(t);
            if (arrive != arriveMs_.cend())
                slack = qMax<qint64>(0, clock_.elapsed() - arrive.value());
        }
        waitedTicks_.remove(t);
        if (slack < minSlackMs_)
            minSlackMs_ = slack;
    }
    waitedTicks_.remove(t);
    arriveMs_.remove(t);
    return true;
}

void OnlineSession::sendChecksum(quint64 tick, quint64 checksum)
{
    if (state_ != State::Running && state_ != State::Matched)
        return;
    localChecksums_.insert(tick, checksum);
    QJsonObject object;
    object.insert("type", "checksum");
    object.insert("tick", int(tick));
    object.insert("hash", QString::number(checksum, 16));
    sendJson(object);
    const auto remote = remoteChecksums_.find(tick);
    if (remote != remoteChecksums_.end()) {
        const quint64 remoteHash = remote.value();
        remoteChecksums_.erase(remote);
        const auto local = localChecksums_.find(tick);
        if (local != localChecksums_.end()) {
            const quint64 localHash = local.value();
            localChecksums_.erase(local);
            if (localHash != remoteHash)
                failDesync(tick, localHash, remoteHash);
        }
    }
}

void OnlineSession::sendBye()
{
    QJsonObject object;
    object.insert("type", "bye");
    sendJson(object);
}

// 每秒发一次 ping 保活并测量往返时延；同一计时器负责静默判定。
void OnlineSession::onHeartbeat()
{
    if (state_ != State::Running)
        return;
    if (clock_.elapsed() - lastPeerMessageMs_ > silentTimeoutMs_) {
        fail(QStringLiteral("对方连接中断"));
        return;
    }
    QJsonObject object;
    object.insert("type", "ping");
    object.insert("t", double(clock_.elapsed()));
    sendJson(object);
}

void OnlineSession::handlePing(const QJsonObject &object)
{
    QJsonObject reply;
    reply.insert("type", "pong");
    reply.insert("t", object.value("t").toDouble());
    sendJson(reply);
}

void OnlineSession::handlePong(const QJsonObject &object)
{
    const qint64 sent = qint64(object.value("t").toDouble(-1));
    if (sent < 0)
        return;
    const qint64 rtt = qMax<qint64>(0, clock_.elapsed() - sent);
    rttSamples_.append(rtt);
    while (rttSamples_.size() > RttSampleCount)
        rttSamples_.removeFirst();
}

// 每 2 秒向对端报告一次输入到达余量：这 2 秒内 slack 的最小值换算成帧数。
// 不同步：本机先留下诊断记录，再通知对端帧号并断开；两端都给出明确提示。
void OnlineSession::failDesync(quint64 tick, quint64 localHash, quint64 remoteHash)
{
    if (state_ != State::Running && state_ != State::Matched)
        return;
    writeDesyncLog(tick, QString::number(localHash, 16), QString::number(remoteHash, 16));
    if (socket_ && socket_->state() == QAbstractSocket::ConnectedState) {
        // 与 abort() 相同的顺序：先撤接收器再写消息，避免同步断开重入。
        QTcpSocket *socket = socket_;
        socket_ = nullptr;
        socket->disconnect(this);
        QJsonObject object;
        object.insert("type", "desync");
        object.insert("tick", int(tick));
        socket->write(QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n');
        socket->flush();
        connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
        socket->disconnectFromHost();
    }
    resetConnection();
    emit desync(tick);
}

// 对端先发现了不同步：记录本机能看到的校验值（对端校验值未知），并给出同样的提示。
void OnlineSession::handleDesync(const QJsonObject &object)
{
    const int tick = object.value("tick").toInt(-1);
    QString localHash = QStringLiteral("-");
    if (tick >= 0) {
        const auto it = localChecksums_.constFind(quint64(tick));
        if (it != localChecksums_.cend())
            localHash = QString::number(it.value(), 16);
    }
    writeDesyncLog(tick < 0 ? 0 : quint64(tick), localHash, QStringLiteral("-"));
    resetConnection();
    emit desync(tick < 0 ? 0 : quint64(tick));
}

// 每次不同步追加一行：时间、帧号、两端校验值、两端构建标识、当前输入延迟。
void OnlineSession::writeDesyncLog(quint64 tick, const QString &localHash,
                                   const QString &remoteHash)
{
    if (dataDirectory_.isEmpty())
        return;
    QFile file(dataDirectory_ + QStringLiteral("/desync.log"));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
        return;
    QTextStream stream(&file);
    stream << QDateTime::currentDateTime().toString(Qt::ISODateWithMs)
           << " tick=" << tick
           << " local=" << localHash
           << " remote=" << remoteHash
           << " localBuild=" << build()
           << " peerBuild=" << (peerBuild_.isEmpty() ? QStringLiteral("-") : peerBuild_)
           << " inputDelay=" << config_.inputDelay
           << '\n';
}

void OnlineSession::onSlackReport()
{
    if (state_ != State::Running)
        return;
    if (!waitedAny_ && minSlackMs_ == NoSlackSample)
        return;  // 这段时间没有推进任何帧，维持上一次的报告
    const double frameMs = 1000.0 / GameEngine::Fps;
    const int frames = waitedAny_ ? 0
        : qRound(qMax<qint64>(0, minSlackMs_) / frameMs);
    waitedAny_ = false;
    minSlackMs_ = NoSlackSample;
    QJsonObject object;
    object.insert("type", "slack");
    object.insert("frames", frames);
    sendJson(object);
}

// 余量决定发送延迟：目标 ≈ 这个方向的网络耗时 + 安全余量。
// 余量为 0（发生过等待）直接跳到“延迟 + 3”；有余量时目标再留 2 帧均衡余量：
// 上调每次最多 1 帧避免过度反应，下调按最小余量直接到位（最小余量保证了安全性）。
void OnlineSession::handleSlack(const QJsonObject &object)
{
    if (state_ != State::Running)
        return;
    const int frames = object.value("frames").toInt(0);
    const int delay = config_.inputDelay;
    if (frames <= 0) {
        pendingDelay_ = qBound(MinInputDelay, delay + 3, MaxInputDelay);
        return;
    }
    const int target = qBound(MinInputDelay, delay - frames + 2, MaxInputDelay);
    if (target > delay)
        pendingDelay_ = qMin(delay + 1, target);
    else
        pendingDelay_ = target;
}

void OnlineSession::sendTestSlack(int frames)
{
    QJsonObject object;
    object.insert("type", "slack");
    object.insert("frames", frames);
    handleSlack(object);
}

// 测试钩子：本端发送延迟指定毫秒，模拟单向网络耗时。到期后按原顺序写出。
void OnlineSession::flushDelayedSends()
{
    const qint64 now = clock_.elapsed();
    while (!delayedSends_.isEmpty() && delayedSends_.first().dueMs <= now) {
        if (socket_ && !muted_)
            socket_->write(delayedSends_.takeFirst().line);
        else
            delayedSends_.takeFirst();
    }
    if (!delayedSends_.isEmpty())
        QTimer::singleShot(int(delayedSends_.first().dueMs - now) + 5, this,
                           &OnlineSession::flushDelayedSends);
}

void OnlineSession::startDiscovery(quint16 discoveryPort)
{
    stopDiscovery();
    if (!discovery_.bind(QHostAddress::AnyIPv4, discoveryPort,
                         QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint))
        return;
    pruneTimer_.start(BeaconIntervalMs);
}

void OnlineSession::stopDiscovery()
{
    discovery_.close();
    beaconTimer_.stop();
    pruneTimer_.stop();
    probeTimer_.stop();
    probeTimeout_.stop();
    probing_ = false;
    rooms_.clear();
}

// 房主每 500 ms 一次宣告：发往每个网段的广播地址，外加本机回环（同机两窗口也能互相发现）。
void OnlineSession::sendBeacon()
{
    if (!server_.isListening())
        return;
    QJsonObject object;
    object.insert("type", "beacon");
    object.insert("version", ProtocolVersion);
    object.insert("build", build());
    object.insert("name", roomName_);
    object.insert("port", int(server_.serverPort()));
    object.insert("code", roomCode_);
    const QByteArray datagram = QJsonDocument(object).toJson(QJsonDocument::Compact);
    for (const auto &interface : QNetworkInterface::allInterfaces()) {
        const auto flags = interface.flags();
        if (!(flags & QNetworkInterface::IsUp) || !(flags & QNetworkInterface::IsRunning)
            || (flags & QNetworkInterface::IsLoopBack))
            continue;
        for (const auto &entry : interface.addressEntries()) {
            if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol)
                continue;
            const QHostAddress broadcast = entry.broadcast();
            if (broadcast.isNull())
                continue;
            discovery_.writeDatagram(datagram, broadcast, beaconPort_);
        }
    }
    discovery_.writeDatagram(datagram, QHostAddress::LocalHost, beaconPort_);
}

// 手输 IP 的加入：向房主的发现端口发 probe，收到宣告后按其中的端口与房间号加入。
bool OnlineSession::joinLanByProbe(const QString &host, quint16 discoveryPort, int timeoutMs)
{
    const QHostAddress target(host.trimmed());
    if (target.isNull()) {
        emit error(QStringLiteral("请填写正确的房主 IP"));
        return false;
    }
    if (discovery_.state() != QAbstractSocket::BoundState)
        startDiscovery(discoveryPort);
    if (discovery_.state() != QAbstractSocket::BoundState) {
        emit error(QStringLiteral("无法监听局域网发现端口：") + discovery_.errorString());
        return false;
    }
    probing_ = true;
    probeTarget_ = target;
    probePort_ = discoveryPort;
    setStatus(QStringLiteral("正在探测房主…"));
    sendProbe();
    probeTimer_.start(ProbeIntervalMs);
    probeTimeout_.start(timeoutMs > 0 ? timeoutMs : ProbeTimeoutMs);
    return true;
}

void OnlineSession::sendProbe()
{
    if (!probing_)
        return;
    QJsonObject object;
    object.insert("type", "probe");
    discovery_.writeDatagram(QJsonDocument(object).toJson(QJsonDocument::Compact),
                             probeTarget_, probePort_);
}

// 收到的宣告按“来源 IP + 端口”去重；探测回复与广播宣告格式相同。
void OnlineSession::readDiscovery()
{
    while (discovery_.state() == QAbstractSocket::BoundState
           && discovery_.hasPendingDatagrams()) {
        QByteArray datagram;
        datagram.resize(int(discovery_.pendingDatagramSize()));
        QHostAddress sender;
        quint16 senderPort = 0;
        if (discovery_.readDatagram(datagram.data(), datagram.size(), &sender, &senderPort) < 0)
            return;
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(datagram, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject())
            continue;
        const QJsonObject object = document.object();
        const QString type = object.value("type").toString();
        // 房主在监听期间只应答探测；宣告与对局数据一律忽略。
        if (isHost_) {
            if (type == QStringLiteral("probe") && state_ == State::Listening) {
                QJsonObject reply;
                reply.insert("type", "beacon");
                reply.insert("version", ProtocolVersion);
                reply.insert("build", build());
                reply.insert("name", roomName_);
                reply.insert("port", int(server_.serverPort()));
                reply.insert("code", roomCode_);
                discovery_.writeDatagram(QJsonDocument(reply).toJson(QJsonDocument::Compact),
                                         sender, senderPort);
            }
            continue;
        }
        if (type != QStringLiteral("beacon")
            || object.value("version").toInt(-1) != ProtocolVersion)
            continue;
        bool portOk = false;
        const int port = object.value("port").toInt(-1);
        const QString name = object.value("name").toString();
        const QString code = object.value("code").toString();
        if (port <= 0 || port > 65535 || name.isEmpty() || code.isEmpty())
            continue;
        DiscoveredRoom room;
        room.name = name;
        room.code = code;
        room.port = quint16(port);
        room.lastSeenMs = clock_.elapsed();
        const QString key = sender.toString() + ':' + QString::number(port);
        // 同一房间会经多个网卡地址重复宣告（各网段广播 + 回环），按房间号合并为一行。
        QString mergedKey = key;
        for (auto it = rooms_.cbegin(); it != rooms_.cend(); ++it) {
            if (it->code == code) {
                mergedKey = it.key();
                break;
            }
        }
        if (mergedKey != key) {
            rooms_[mergedKey].lastSeenMs = room.lastSeenMs;
        } else {
            const bool isNew = !rooms_.contains(key);
            rooms_.insert(key, room);
            if (isNew)
                emit roomFound(key, sender.toString(), room.port, room.name, room.code);
        }
        if (probing_ && sender == probeTarget_) {
            probing_ = false;
            probeTimer_.stop();
            probeTimeout_.stop();
            joinLan(sender.toString(), room.port, room.code);
        }
    }
}

void OnlineSession::pruneRooms()
{
    const qint64 now = clock_.elapsed();
    for (auto it = rooms_.begin(); it != rooms_.end();) {
        if (now - it->lastSeenMs > RoomExpiryMs) {
            emit roomExpired(it.key());
            it = rooms_.erase(it);
        } else {
            ++it;
        }
    }
}

int OnlineSession::encodeInput(const Input &input)
{
    return (input.left ? 1 : 0)
        | (input.right ? 2 : 0)
        | (input.up ? 4 : 0)
        | (input.down ? 8 : 0)
        | (input.slow ? 16 : 0)
        | (input.bomb ? 32 : 0);
}

Input OnlineSession::decodeInput(int bits)
{
    Input input;
    input.left = bits & 1;
    input.right = bits & 2;
    input.up = bits & 4;
    input.down = bits & 8;
    input.slow = bits & 16;
    input.bomb = bits & 32;
    return input;
}
