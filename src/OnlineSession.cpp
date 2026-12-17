#include "OnlineSession.h"

#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QRandomGenerator>

namespace {
constexpr int ProtocolVersion = 1;
constexpr int LanInputDelay = 4;
constexpr int ServerInputDelay = 6;
constexpr int MaxLineBytes = 64 * 1024;
}

OnlineSession::OnlineSession(QObject *parent) : QObject(parent)
{
    connect(&server_, &QTcpServer::newConnection, this, &OnlineSession::onNewConnection);
}

OnlineSession::~OnlineSession()
{
    resetConnection();
}

void OnlineSession::resetConnection()
{
    state_ = State::Idle;
    server_.close();
    while (server_.hasPendingConnections()) {
        if (auto *pending = server_.nextPendingConnection())
            pending->deleteLater();
    }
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

void OnlineSession::abort()
{
    resetConnection();
}

bool OnlineSession::hostLan(quint16 port, const OnlineConfig &config)
{
    resetConnection();
    role_ = Role::LanHost;
    isHost_ = true;
    config_ = config;
    config_.allyDurability = qBound(1, config_.allyDurability, 9);
    config_.allyRespawnSeconds = qBound(1, config_.allyRespawnSeconds, 10);
    config_.inputDelay = LanInputDelay;
    roomCode_ = QString::number(QRandomGenerator::global()->bounded(100000, 1000000));
    if (!server_.listen(QHostAddress::AnyIPv4, port)) {
        const QString reason = server_.errorString();
        resetConnection();
        emit error(QStringLiteral("无法监听局域网端口：") + reason);
        return false;
    }
    state_ = State::Listening;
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

void OnlineSession::onNewConnection()
{
    if (state_ != State::Listening)
        return;
    QTcpSocket *peer = server_.nextPendingConnection();
    if (!peer)
        return;
    server_.close();
    peer->setParent(this);
    socket_ = peer;
    attachSocket(peer, false);
    state_ = State::WaitHello;
    setStatus(QStringLiteral("玩家2已连接，正在握手…"));
    if (peer->bytesAvailable() > 0)
        onReadyRead();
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
    if (socket_)
        socket_->write(line);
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
    sendJson(object);
}

void OnlineSession::sendStart()
{
    QJsonObject object;
    object.insert("type", "start");
    object.insert("version", ProtocolVersion);
    object.insert("code", roomCode_);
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
    const QString type = object.value("type").toString();
    if (type == QStringLiteral("error")) {
        fail(object.value("message").toString(QStringLiteral("联机出错")));
    } else if (type == QStringLiteral("hello") && isHost_ && state_ == State::WaitHello) {
        handleHello(object);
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

void OnlineSession::handleHello(const QJsonObject &object)
{
    const int version = object.value("version").toInt(-1);
    const QString code = object.value("code").toString();
    if (version != ProtocolVersion || code != roomCode_) {
        fail(QStringLiteral("房间号或协议版本不一致"));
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
    const int durability = object.value("allyDurability").toInt(0);
    const int respawn = object.value("allyRespawnSeconds").toInt(0);
    const int delay = object.value("inputDelay").toInt(0);
    if (version != ProtocolVersion || code != roomCode_) {
        fail(QStringLiteral("房间号或协议版本不一致"));
        return;
    }
    if (durability < 1 || durability > 9 || respawn < 1 || respawn > 10
        || delay < 1 || delay > 30) {
        fail(QStringLiteral("房主发送的开局参数不合法"));
        return;
    }
    config_.allyDurability = durability;
    config_.allyRespawnSeconds = respawn;
    config_.inputDelay = delay;
    state_ = State::Matched;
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
            emit desync(t);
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
    setStatus(QStringLiteral("对局开始"));
}

bool OnlineSession::tryStep(const Input &localSample, Input *playerInput,
                            Input *allyInput, quint64 *tick)
{
    if (state_ != State::Running || !playerInput || !allyInput || !tick)
        return false;
    const quint64 t = nextTick_;
    if (!localInputs_.contains(t) || !remoteInputs_.contains(t))
        return false;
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
    const quint64 future = t + quint64(config_.inputDelay);
    localInputs_.insert(future, localSample);
    sendInput(future, localSample);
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
                emit desync(tick);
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
