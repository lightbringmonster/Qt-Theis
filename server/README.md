# 幻月谭服务器：联机中继与排行榜

本目录包含两个互相独立的服务，**不修改也不依赖现有 `reconcile`（8080）**：

| 服务 | 程序 | 端口 | 作用 |
|---|---|---|---|
| 联机中继 | `LunarRelay.java`，Java 17 | 19000/TCP | 按 6 位房间号配对两名玩家，配对后转发每帧按键和状态校验行 |
| 排行榜 API | `lunar_leaderboard.py`，Python 3.6+ | 19001/TCP | 账号注册/登录、单人模式成绩上传、个人最高分排行榜 |

两个服务都没有账号以外的持久玩家数据。中继不落盘；排行榜的 SQLite 数据库在 `/root/lunar-leaderboard/data/leaderboard.sqlite3`。

## 组件

- `LunarRelay.java`：纯 TCP 文本协议。客户端发送 `CREATE` / `JOIN <code>`，配对后按 JSON 行双向转发。限制单行长度、连接数、等待房间数，并设置等待超时。
- `lunar_leaderboard.py`：HTTP JSON API + SQLite，只用 Python 标准库。密码用 PBKDF2-HMAC-SHA256 + 随机盐保存，登录令牌只保存 SHA-256 摘要。只接收单人模式成绩，每个账号只保存最高分。
- `systemd/lunar-relay.service`、`systemd/lunar-leaderboard.service`：服务器上使用的独立 systemd 单元。

## 本地开发

Java 中继需要 JDK 17：

```bash
javac -encoding UTF-8 -d classes LunarRelay.java
java -Xms16m -Xmx64m -cp classes LunarRelay 19000
```

排行榜服务需要 Python 3（代码兼容 3.6）：

```bash
python3 lunar_leaderboard.py --host 127.0.0.1 --port 19001 --db /tmp/leaderboard.sqlite3
```

测试：

- `NetworkTest` 会在回环地址临时编译并启动 Java 中继，验证 LAN/服务器锁步和状态校验。
- `LeaderboardTest` 会在回环地址临时启动排行榜服务，验证注册、登录、上传、最高分和排名。需要 Python 3；Windows 上若 `python3` 不是真实解释器，可用环境变量 `LUNAR_PYTHON` 指定真实 `python.exe`。
- 2026-12-17 在服务器 Python 3.6.8 上用临时实例跑过完整 API 自测：健康检查、注册、重复注册、错误密码、登录、高低分上传、个人最高分、排行榜、退出后令牌失效均通过。
- 排行榜地址可在测试或开发时用环境变量 `LUNAR_LEADERBOARD_URL` 覆盖，客户端默认是 `http://49.233.184.2:19001`。

## 排行榜 API

所有响应均为 JSON。失败时返回 `{"ok":false,"error":"..."}` 和对应的 HTTP 状态码。

| 方法和路径 | 认证 | 说明 |
|---|---|---|
| `GET /api/health` | 否 | 健康检查 |
| `POST /api/register` | 否 | 请求 `{username,password}`，成功返回令牌和用户名 |
| `POST /api/login` | 否 | 请求 `{username,password}`，成功返回令牌和用户名 |
| `POST /api/logout` | Bearer | 注销当前令牌 |
| `GET /api/me` | Bearer | 返回当前用户名 |
| `GET /api/leaderboard?limit=50` | 否 | 按最高分降序返回排行榜（最多 100 条） |
| `POST /api/scores` | Bearer | 上传一次单人模式成绩 |

上传成绩请求：

```json
{
  "mode": "single",
  "score": 123456,
  "cleared": true,
  "kills": 123,
  "graze": 45,
  "lives": 2,
  "durationMs": 360000
}
```

用户名限 2–16 位中文、字母、数字或下划线，密码 6–128 位。客户端登录后把登录令牌保存在本机 `settings.ini`，不保存密码。排行榜只显示每个账号的最高分；上传低分不会刷新榜单。

## 当前服务器部署（2026-12-17）

服务器为腾讯云 CentOS 7.6，现有 `reconcile` 占用 8080，未改动。

```bash
/root/lunar-relay/LunarRelay.java        # 已编译为 .class
/root/lunar-leaderboard/lunar_leaderboard.py
/root/lunar-leaderboard/data/leaderboard.sqlite3
/etc/systemd/system/lunar-relay.service
/etc/systemd/system/lunar-leaderboard.service
```

已执行并验证：

```bash
systemctl enable --now lunar-relay lunar-leaderboard
firewall-cmd --permanent --add-port=19000/tcp
firewall-cmd --permanent --add-port=19001/tcp
firewall-cmd --reload
```

部署后 `reconcile`、`lunar-relay`、`lunar-leaderboard` 均为 active；本机 `curl http://127.0.0.1:19001/api/health` 成功，`http://127.0.0.1:8080/` 仍返回 200。部署前的端口列表保存在 `/root/backup`。

腾讯云控制台已为该实例防火墙加入 `TCP 19000` 和 `TCP 19001` 入站规则。2026-12-17 公网实测通过：健康接口可达，中继 CREATE/JOIN/PAIRED/双向转发通过，排行榜注册/登录/上传/个人最高分/排名/退出通过；测试账号已删除，排行榜为空。现有 8080 和 22 规则未改。

## 服务器检查命令

```bash
systemctl is-active reconcile lunar-relay lunar-leaderboard
firewall-cmd --list-ports
ss -lntp | grep -E ':(8080|19000|19001)[[:space:]]'
curl -sS -m 5 http://127.0.0.1:19001/api/health
curl -sS -m 5 -o /dev/null -w '%{http_code}\n' http://127.0.0.1:8080/
journalctl -u lunar-relay -n 30 --no-pager
journalctl -u lunar-leaderboard -n 30 --no-pager
```

## 注意

- 排行榜目前是 **HTTP 明文**，登录密码和令牌在网络中未加密；不要让玩家复用重要账号的密码。服务端只做 PBKDF2 密码哈希、字段范围校验和基础数据校验，无法阻止被改造的客户端伪造成绩，也没有登录限流和找回密码。
- SQLite 数据库包含账号哈希与成绩；备份前建议先停止 `lunar-leaderboard`，再使用 SQLite 的在线备份或 `cp` 复制整个数据目录。
- 修改防火墙、添加 systemd 单元或复制文件前应先取得服务器所有者确认；任何操作都要先确认 `reconcile` 的 8080 仍正常。
- 客户端协议约定中继端口为 19000/TCP、排行榜端口为 19001/TCP；修改端口需要同步修改客户端。
