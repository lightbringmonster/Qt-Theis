#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""幻月谭排行榜 API。

只使用 Python 3 标准库和 SQLite：
  * 用户名 + 密码注册/登录，PBKDF2-HMAC-SHA256 加盐保存密码；
  * 登录令牌只把 SHA-256 摘要存进数据库；
  * 目前只接收单人模式的成绩，每个账号只保留最高分；
  * 监听 HTTP，默认 19001/TCP。

为了兼容 CentOS 7 常见的 Python 3.6，代码不使用 3.7+ 才有的标准库 API。
"""

import argparse
import hashlib
import hmac
import http.server
import json
import os
import secrets
import socketserver
import sqlite3
import sys
import threading
import time
import traceback
from urllib.parse import parse_qs, urlparse

DEFAULT_HOST = "0.0.0.0"
DEFAULT_PORT = 19001
DEFAULT_DB = "/root/lunar-leaderboard/data/leaderboard.sqlite3"
MAX_BODY = 4096
PBKDF2_ITERATIONS = 120000
TOKEN_SECONDS = 30 * 24 * 60 * 60

DB = None
DB_LOCK = threading.Lock()


def utc_iso(timestamp):
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(timestamp))


def token_hash(token):
    return hashlib.sha256(token.encode("utf-8")).hexdigest()


def password_hash(password, salt, iterations):
    return hashlib.pbkdf2_hmac(
        "sha256", password.encode("utf-8"), salt, iterations, dklen=32
    )


def valid_username(value):
    if not isinstance(value, str):
        return False
    value = value.strip()
    if len(value) < 2 or len(value) > 16:
        return False
    return all(ch.isalnum() or ch == "_" for ch in value)


def valid_password(value):
    return isinstance(value, str) and 6 <= len(value) <= 128


def quote_identifier(value):
    return '"' + value.replace('"', '""') + '"'


def init_db(path):
    global DB
    directory = os.path.dirname(path)
    if directory:
        os.makedirs(directory, exist_ok=True)
    DB = sqlite3.connect(path, check_same_thread=False)
    DB.row_factory = sqlite3.Row
    DB.execute("PRAGMA foreign_keys=ON")
    DB.execute("PRAGMA busy_timeout=5000")
    DB.execute("PRAGMA journal_mode=WAL")
    DB.execute("PRAGMA synchronous=NORMAL")
    DB.executescript(
        """
        CREATE TABLE IF NOT EXISTS users (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            username TEXT NOT NULL,
            username_key TEXT NOT NULL UNIQUE,
            salt BLOB NOT NULL,
            password_hash BLOB NOT NULL,
            iterations INTEGER NOT NULL,
            created_at INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS tokens (
            token_hash TEXT PRIMARY KEY,
            user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
            expires_at INTEGER NOT NULL,
            created_at INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS scores (
            user_id INTEGER PRIMARY KEY REFERENCES users(id) ON DELETE CASCADE,
            score INTEGER NOT NULL,
            cleared INTEGER NOT NULL,
            kills INTEGER NOT NULL,
            graze INTEGER NOT NULL,
            lives INTEGER NOT NULL,
            duration_ms INTEGER NOT NULL,
            submitted_at INTEGER NOT NULL
        );
        CREATE INDEX IF NOT EXISTS scores_rank
            ON scores(score DESC, submitted_at ASC);
        """
    )
    DB.execute("DELETE FROM tokens WHERE expires_at <= ?", (int(time.time()),))
    DB.commit()


def create_token_locked(user_id):
    token = secrets.token_urlsafe(32)
    now = int(time.time())
    DB.execute(
        "INSERT INTO tokens(token_hash, user_id, expires_at, created_at) VALUES (?, ?, ?, ?)",
        (token_hash(token), user_id, now + TOKEN_SECONDS, now),
    )
    DB.commit()
    return token


def current_user(handler):
    header = handler.headers.get("Authorization", "")
    if not header.startswith("Bearer "):
        return None
    token = header[7:].strip()
    if not token:
        return None
    with DB_LOCK:
        row = DB.execute(
            """
            SELECT users.id, users.username
            FROM tokens JOIN users ON users.id = tokens.user_id
            WHERE tokens.token_hash = ? AND tokens.expires_at > ?
            """,
            (token_hash(token), int(time.time())),
        ).fetchone()
    return row


def int_field(body, name, minimum, maximum):
    value = body.get(name)
    if type(value) is not int:
        raise ValueError("字段 %s 必须是整数" % name)
    if value < minimum or value > maximum:
        raise ValueError("字段 %s 超出允许范围" % name)
    return value


class Handler(http.server.BaseHTTPRequestHandler):
    server_version = "LunarLeaderboard/1.0"

    def log_message(self, fmt, *args):
        # 不把请求头（可能含登录令牌）写进日志；异常由 dispatch 输出。
        return

    def send_json(self, status, payload):
        data = json.dumps(payload, ensure_ascii=False, separators=(",", ":")).encode(
            "utf-8"
        )
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def fail(self, status, message):
        self.send_json(status, {"ok": False, "error": message})

    def read_json(self):
        length_text = self.headers.get("Content-Length", "0")
        try:
            length = int(length_text)
        except ValueError:
            raise ValueError("请求长度不合法")
        if length <= 0 or length > MAX_BODY:
            raise ValueError("请求内容过大或为空")
        raw = self.rfile.read(length)
        try:
            body = json.loads(raw.decode("utf-8"))
        except (UnicodeDecodeError, ValueError):
            raise ValueError("请求不是合法 JSON")
        if not isinstance(body, dict):
            raise ValueError("请求必须是 JSON 对象")
        return body

    def do_GET(self):
        self.dispatch("GET")

    def do_POST(self):
        self.dispatch("POST")

    def dispatch(self, method):
        parsed = urlparse(self.path)
        try:
            if method == "GET" and parsed.path == "/api/health":
                self.send_json(
                    200,
                    {
                        "ok": True,
                        "service": "lunar-leaderboard",
                        "time": utc_iso(int(time.time())),
                    },
                )
                return
            if method == "GET" and parsed.path == "/api/leaderboard":
                self.leaderboard(parsed)
                return
            if method == "GET" and parsed.path == "/api/me":
                user = current_user(self)
                if user is None:
                    self.fail(401, "登录已失效，请重新登录")
                    return
                self.send_json(200, {"ok": True, "username": user["username"]})
                return
            if method == "POST" and parsed.path == "/api/register":
                self.register()
                return
            if method == "POST" and parsed.path == "/api/login":
                self.login()
                return
            if method == "POST" and parsed.path == "/api/logout":
                self.logout()
                return
            if method == "POST" and parsed.path == "/api/scores":
                self.upload_score()
                return
            self.fail(404, "接口不存在")
        except ValueError as error:
            self.fail(400, str(error))
        except Exception:
            traceback.print_exc()
            self.fail(500, "服务器内部错误")

    def register(self):
        body = self.read_json()
        username = body.get("username", "")
        password = body.get("password", "")
        if not isinstance(username, str) or not valid_username(username):
            raise ValueError("用户名需为 2-16 位中文、字母、数字或下划线")
        username = username.strip()
        if not valid_password(password):
            raise ValueError("密码长度需为 6-128 位")
        salt = secrets.token_bytes(16)
        iteration_count = PBKDF2_ITERATIONS
        digest = password_hash(password, salt, iteration_count)
        with DB_LOCK:
            try:
                DB.execute(
                    """
                    INSERT INTO users(username, username_key, salt, password_hash,
                                      iterations, created_at)
                    VALUES (?, ?, ?, ?, ?, ?)
                    """,
                    (
                        username,
                        username.casefold(),
                        sqlite3.Binary(salt),
                        sqlite3.Binary(digest),
                        iteration_count,
                        int(time.time()),
                    ),
                )
                user_id = DB.execute("SELECT last_insert_rowid()").fetchone()[0]
                DB.commit()
            except sqlite3.IntegrityError:
                DB.rollback()
                raise ValueError("用户名已被注册")
            token = create_token_locked(user_id)
        self.send_json(200, {"ok": True, "username": username, "token": token})

    def login(self):
        body = self.read_json()
        username = body.get("username", "")
        password = body.get("password", "")
        if not isinstance(username, str) or not isinstance(password, str):
            raise ValueError("用户名或密码格式不正确")
        username = username.strip()
        with DB_LOCK:
            user = DB.execute(
                "SELECT * FROM users WHERE username_key = ?", (username.casefold(),)
            ).fetchone()
        if user is None:
            # 保持与存在用户相近的计算成本，避免通过耗时枚举用户名。
            password_hash(password, b"0" * 16, PBKDF2_ITERATIONS)
            self.fail(401, "用户名或密码错误")
            return
        expected = bytes(user["password_hash"])
        actual = password_hash(password, bytes(user["salt"]), int(user["iterations"]))
        if not hmac.compare_digest(expected, actual):
            self.fail(401, "用户名或密码错误")
            return
        with DB_LOCK:
            token = create_token_locked(int(user["id"]))
        self.send_json(200, {"ok": True, "username": user["username"], "token": token})

    def logout(self):
        header = self.headers.get("Authorization", "")
        if not header.startswith("Bearer "):
            self.fail(401, "登录已失效，请重新登录")
            return
        token = header[7:].strip()
        if not token:
            self.fail(401, "登录已失效，请重新登录")
            return
        with DB_LOCK:
            DB.execute("DELETE FROM tokens WHERE token_hash = ?", (token_hash(token),))
            DB.commit()
        self.send_json(200, {"ok": True})

    def leaderboard(self, parsed):
        query = parse_qs(parsed.query)
        limit_text = query.get("limit", ["50"])[0]
        try:
            limit = int(limit_text)
        except ValueError:
            limit = 50
        limit = max(1, min(100, limit))
        with DB_LOCK:
            rows = DB.execute(
                """
                SELECT users.username, scores.score, scores.cleared, scores.kills,
                       scores.graze, scores.duration_ms, scores.submitted_at
                FROM scores JOIN users ON users.id = scores.user_id
                ORDER BY scores.score DESC, scores.submitted_at ASC, users.username ASC
                LIMIT ?
                """,
                (limit,),
            ).fetchall()
        entries = []
        for index, row in enumerate(rows):
            entries.append(
                {
                    "rank": index + 1,
                    "username": row["username"],
                    "score": row["score"],
                    "cleared": bool(row["cleared"]),
                    "kills": row["kills"],
                    "graze": row["graze"],
                    "durationMs": row["duration_ms"],
                    "submittedAt": utc_iso(row["submitted_at"]),
                }
            )
        self.send_json(200, {"ok": True, "entries": entries})

    def upload_score(self):
        user = current_user(self)
        if user is None:
            self.fail(401, "登录已失效，请重新登录")
            return
        body = self.read_json()
        if body.get("mode") != "single":
            raise ValueError("排行榜目前只接收单人模式成绩")
        score = int_field(body, "score", 0, 100000000)
        kills = int_field(body, "kills", 0, 1000000)
        graze = int_field(body, "graze", 0, 10000000)
        lives = int_field(body, "lives", 0, 3)
        duration_ms = int_field(body, "durationMs", 0, 10800000)
        cleared_value = body.get("cleared")
        if type(cleared_value) is not bool:
            raise ValueError("字段 cleared 必须是布尔值")
        cleared = 1 if cleared_value else 0
        if cleared and lives <= 0:
            raise ValueError("通关成绩的生命值必须大于 0")
        if not cleared and lives != 0:
            raise ValueError("失败成绩的生命值必须为 0")
        now = int(time.time())
        with DB_LOCK:
            existing = DB.execute(
                "SELECT * FROM scores WHERE user_id = ?", (int(user["id"]),)
            ).fetchone()
            improved = existing is None or score > int(existing["score"])
            if improved:
                if existing is None:
                    DB.execute(
                        """
                        INSERT INTO scores(user_id, score, cleared, kills, graze,
                                           lives, duration_ms, submitted_at)
                        VALUES (?, ?, ?, ?, ?, ?, ?, ?)
                        """,
                        (
                            int(user["id"]),
                            score,
                            cleared,
                            kills,
                            graze,
                            lives,
                            duration_ms,
                            now,
                        ),
                    )
                else:
                    DB.execute(
                        """
                        UPDATE scores SET score = ?, cleared = ?, kills = ?, graze = ?,
                                          lives = ?, duration_ms = ?, submitted_at = ?
                        WHERE user_id = ?
                        """,
                        (
                            score,
                            cleared,
                            kills,
                            graze,
                            lives,
                            duration_ms,
                            now,
                            int(user["id"]),
                        ),
                    )
                DB.commit()
                best_score = score
                best_time = now
            else:
                best_score = int(existing["score"])
                best_time = int(existing["submitted_at"])
            rank = DB.execute(
                """
                SELECT COUNT(*) + 1
                FROM scores JOIN users ON users.id = scores.user_id
                WHERE scores.score > ?
                   OR (scores.score = ? AND scores.submitted_at < ?)
                   OR (scores.score = ? AND scores.submitted_at = ? AND users.username < ?)
                """,
                (best_score, best_score, best_time, best_score, best_time, user["username"]),
            ).fetchone()[0]
        message = "成绩已更新" if improved else "本次成绩未超过个人最高分"
        self.send_json(
            200,
            {
                "ok": True,
                "improved": improved,
                "bestScore": best_score,
                "rank": int(rank),
                "message": message,
            },
        )


class ThreadedHTTPServer(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True
    request_queue_size = 64


def main():
    parser = argparse.ArgumentParser(description="Lunar Phantasm leaderboard API")
    parser.add_argument("--host", default=DEFAULT_HOST)
    parser.add_argument("--port", type=int, default=DEFAULT_PORT)
    parser.add_argument("--db", default=DEFAULT_DB)
    args = parser.parse_args()
    init_db(args.db)
    server = ThreadedHTTPServer((args.host, args.port), Handler)
    print(
        "LunarLeaderboard listening on %s:%d (db=%s)"
        % (args.host, args.port, args.db),
        flush=True,
    )
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
        with DB_LOCK:
            DB.close()


if __name__ == "__main__":
    main()
