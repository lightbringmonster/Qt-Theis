import java.io.BufferedWriter;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.OutputStreamWriter;
import java.io.Reader;
import java.io.Writer;
import java.net.InetSocketAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.security.SecureRandom;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.Locale;

// 《幻月谭》双人联机中继：先按房间号配对，再把双方的 JSON 行原样互相转发。
// 只使用 JDK 17 标准库，不保存账号、游戏状态或大模型 Key。
public final class LunarRelay {
    private static final int MAX_LINE = 8192;
    private static final int MAX_CLIENTS = 64;
    private static final int MAX_ROOMS = 32;
    private static final int WAIT_SECONDS = 300;
    private static final SecureRandom RANDOM = new SecureRandom();
    private static final ConcurrentHashMap<String, Room> ROOMS = new ConcurrentHashMap<>();
    private static final AtomicInteger CLIENTS = new AtomicInteger();

    private static final class Conn {
        final Socket socket;
        final LineReader reader;
        final Writer writer;
        final AtomicBoolean closed = new AtomicBoolean();

        Conn(Socket socket) throws IOException {
            this.socket = socket;
            this.reader = new LineReader(
                new InputStreamReader(socket.getInputStream(), StandardCharsets.UTF_8), MAX_LINE);
            this.writer = new BufferedWriter(
                new OutputStreamWriter(socket.getOutputStream(), StandardCharsets.UTF_8));
        }

        void send(String line) throws IOException {
            writer.write(line);
            writer.write('\n');
            writer.flush();
        }

        void close() {
            if (closed.compareAndSet(false, true)) {
                try {
                    socket.close();
                } catch (IOException ignored) {
                }
                CLIENTS.decrementAndGet();
            }
        }
    }

    private static final class Room {
        final String code;
        final Conn host;
        final CountDownLatch paired = new CountDownLatch(1);
        final AtomicBoolean taken = new AtomicBoolean();

        Room(String code, Conn host) {
            this.code = code;
            this.host = host;
        }
    }

    // 有长度上限的逐行读取，避免一个连接发超长行把服务器内存吃光。
    private static final class LineReader {
        private final Reader in;
        private final int max;
        private final char[] buffer = new char[4096];
        private int pos = 0, len = 0;

        LineReader(Reader in, int max) {
            this.in = in;
            this.max = max;
        }

        String readLine() throws IOException {
            StringBuilder line = new StringBuilder();
            while (true) {
                if (pos >= len) {
                    len = in.read(buffer);
                    pos = 0;
                    if (len < 0)
                        return line.length() == 0 ? null : line.toString();
                }
                char c = buffer[pos++];
                if (c == '\n') {
                    int n = line.length();
                    if (n > 0 && line.charAt(n - 1) == '\r')
                        line.setLength(n - 1);
                    return line.toString();
                }
                if (line.length() >= max)
                    throw new IOException("line too long");
                line.append(c);
            }
        }
    }

    private static String newRoomCode() {
        return String.format(Locale.ROOT, "%06d", RANDOM.nextInt(1_000_000));
    }

    private static void startRelay(Conn host, Conn guest) {
        try {
            // 配对后 60 秒没有读写就断开，避免静默断开的连接占住线程和 CLIENTS 计数。
            host.socket.setSoTimeout(60_000);
            guest.socket.setSoTimeout(60_000);
        } catch (IOException e) {
            host.close();
            guest.close();
            return;
        }
        Thread a = new Thread(() -> relay(host, guest), "relay-host-to-guest");
        Thread b = new Thread(() -> relay(guest, host), "relay-guest-to-host");
        a.setDaemon(true);
        b.setDaemon(true);
        a.start();
        b.start();
    }

    private static void relay(Conn from, Conn to) {
        try {
            String line;
            while ((line = from.reader.readLine()) != null)
                to.send(line);
        } catch (IOException ignored) {
        } finally {
            from.close();
            to.close();
            System.out.println("connection closed, active=" + CLIENTS.get());
        }
    }

    private static void handle(Socket socket) {
        Conn conn = null;
        try {
            socket.setSoTimeout(30000);
            conn = new Conn(socket);
            String line = conn.reader.readLine();
            if (line == null) {
                conn.close();
                return;
            }
            line = line.trim();
            if (line.equals("CREATE")) {
                if (ROOMS.size() >= MAX_ROOMS) {
                    conn.send("ERROR server_busy");
                    conn.close();
                    return;
                }
                Room room = null;
                String code = null;
                for (int i = 0; i < 100 && room == null; ++i) {
                    code = newRoomCode();
                    Room candidate = new Room(code, conn);
                    if (ROOMS.putIfAbsent(code, candidate) == null)
                        room = candidate;
                }
                if (room == null) {
                    conn.send("ERROR no_room_code");
                    conn.close();
                    return;
                }
                System.out.println("room created " + code);
                conn.send("CREATED " + code);
                boolean paired = room.paired.await(WAIT_SECONDS, TimeUnit.SECONDS);
                if (!paired) {
                    ROOMS.remove(code, room);
                    try {
                        conn.send("ERROR timeout");
                    } catch (IOException ignored) {
                    }
                    conn.close();
                }
                // 已配对时由 JOIN 的处理线程启动双向转发，这里不能关闭连接。
            } else if (line.startsWith("JOIN ")) {
                String code = line.substring(5).trim();
                Room room = ROOMS.remove(code);
                if (room == null || !room.taken.compareAndSet(false, true)) {
                    conn.send("ERROR room_not_found");
                    conn.close();
                    return;
                }
                try {
                    room.host.send("PAIRED");
                    conn.send("PAIRED");
                } catch (IOException e) {
                    room.host.close();
                    conn.close();
                    return;
                }
                room.paired.countDown();
                System.out.println("room paired " + code);
                startRelay(room.host, conn);
            } else {
                conn.send("ERROR bad_request");
                conn.close();
            }
        } catch (IOException | InterruptedException e) {
            if (conn != null)
                conn.close();
        }
    }

    public static void main(String[] args) throws Exception {
        int port = 19000;
        if (args.length > 0)
            port = Integer.parseInt(args[0]);
        try (ServerSocket server = new ServerSocket()) {
            server.setReuseAddress(true);
            server.bind(new InetSocketAddress("0.0.0.0", port));
            System.out.println("LunarRelay listening on 0.0.0.0:" + port);
            while (true) {
                Socket socket = server.accept();
                if (CLIENTS.incrementAndGet() > MAX_CLIENTS) {
                    CLIENTS.decrementAndGet();
                    try {
                        socket.close();
                    } catch (IOException ignored) {
                    }
                    continue;
                }
                Thread thread = new Thread(() -> handle(socket), "lunar-client");
                thread.setDaemon(true);
                thread.start();
            }
        }
    }
}
