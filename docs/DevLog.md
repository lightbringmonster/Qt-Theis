# 开发日志

## 2026-12-18 · 主界面帧率优化（菜单 34ms/帧 → 2.7ms/帧）

- **现象**：对局 120 FPS 流畅，但主菜单/设置/战绩等界面明显卡顿，体验割裂。
- **定位**：`UiTest` 新增 `menuPaintCost` 离屏测量——整帧 33.6ms（中位），其中背景整幅缩放只占 1.3ms，**其余 32ms 全部花在文字路径上**：`paintMenu`/`paintHome` 每帧对每个菜单项调用 `Artwork::outlined()`，重新 `addText` 构建路径并做三层描边填充；菜单重绘间隔 32ms，每帧都在超时。对局里同样的文字早已用 `GameWidget::Glyph` 缓存解决。
- **修复**：把 `GameWidget::Glyph` 方案搬到菜单——新增 `MainWindow::outlinedText()`，描边文字按设备分辨率缓存成贴图（键含缩放/文本/字体/颜色），命中即贴图搬运。主菜单 7 个菜单项走缓存；亮度按 8 级量化，选择动画期间不至于每帧重建。94px 标题保持原样直接绘制。
- **首版回归（当天修复）**：主菜单贴图绘制用了 `resetTransform()`，丢掉了 fit 变换——窗口非恰好 1008×756（如宽屏两侧留边）时菜单项整体偏移，真机上表现为"主界面布局乱了"；正是 DevLog 早前记录过的"像素回归必须在非 4:3 窗口下测"这一坑。修复为 GameWidget `blitAt` 同款约定：锚点经 `deviceTransform().map()` 映射到设备坐标，`scale(1/m11)` 后绘制；标题也顺带恢复为原本的墨字+金色投影（首版误画成金色主层）。`centeredHome` 测试新增 `21-home-wide` 宽屏主菜单截图，把这一回归固定住。
- **效果**：`menuPaintCost` 中位 33.6ms → 2.7ms（约 12 倍，1.25 倍缩放下实测），主菜单可稳定 60 FPS+；对局路径未动。
- **回归**：离屏截图（4:3 与 1280×720 宽屏、1.25 缩放）比对正常；全套 CTest 通过。

## 2026-12-17 · V2.0 联机体验与健壮性（任务书 docs/V2.0-Tasks.md）

起点：合并 120 帧渲染后的 V1 联机（局域网 19000/TCP + 服务器中继，固定 4/6 帧输入延迟，协议版本 1）。
以下按任务书顺序逐项实施，每项单独提交；T6（输入改走 UDP）待 T4 实测数据后再决定。

### T2 握手加固

- **占用房间前先校验**：`onNewConnection()` 不再收到第一个连接就关闭监听。新连接进入等待握手列表（最多 4 个，5 秒超时）；只有收到 `hello` 且房间号、协议版本、构建标识全部一致才转正并关闭监听。房间号不一致回复 `{"type":"error","message":"房间号不一致"}` 后优雅断开该连接，监听保持；超时未握手或首条消息非 `hello` 直接断开，监听保持。拒绝时先写完再 `disconnectFromHost()`，避免对端只看到"连接已断开"。
- **构建标识**：格式 `协议版本/提交短哈希/编译器-架构`（如 `2/d35f9b1/msvc-x64`）。CMake 配置阶段读取 `git rev-parse --short HEAD` 并按编译器选择 `msvc`/`mingw`，经 `target_compile_definitions` 写入 `LUNAR_BUILD_COMMIT`/`LUNAR_BUILD_CCARCH`。`hello` 与 `start` 均携带 `build` 字段，两端各自比对，不一致提示"双方游戏版本不一致，请更新到同一版本"并拒绝配对；协议版本不匹配提示"双方版本不一致"。服务器模式沿用同一套校验。
- **协议版本** 1 → 2。旧版客户端连接会得到版本不一致提示，不再配对。
- 测试：`NetworkTest` 新增 `handshakeWrongCode`（错误房间号被拒、提示正确、同一房间仍可加入）、`handshakeSilentTimeout`（不发 hello 的连接 5 秒被断、房间仍可用）、`handshakeBuildMismatch`（改写本端构建标识后配对被拒、正常玩家仍可加入）。全套 NetworkTest、UiTest 通过。

### T3 心跳与断开

- **心跳与往返时延**：进入 `Running` 后每秒发送 `{"type":"ping","t":<本地毫秒>}`，对端原值回 `pong`；往返时延 = 收到 pong 的本地时间 − t，保留最近 10 次的平均值，联机 HUD 显示"往返 N ms"（`GameWidget::onlineRtt`，MainWindow 每帧回填）。
- **静默判定**：对局中收到的任何对端消息（输入、校验、pong）都刷新计时；连续 10 秒无消息调用 `fail("对方连接中断")`，同一秒级计时器负责发送 ping。
- **主动退出**：`abort()` 在对局进行中先发 `{"type":"bye"}`、flush 后 `disconnectFromHost()` 优雅关闭；对端收到 bye 立即提示"对方已退出对局"（新信号 `peerLeft`），不再显示"连接已断开"。窗口关闭（`MainWindow::closeEvent`）走同一入口。
- **中继回收**：`LunarRelay.startRelay()` 在配对后把读写超时改为 60 秒，超时或静默断开即关闭双方连接；每次连接关闭打印 `active=N`。本机验证：CREATE/JOIN/PAIRED 后双方直接断开，中继输出 `connection closed, active=1`、`connection closed, active=0`，CLIENTS 计数归零。
- 测试：`NetworkTest` 新增 `heartbeatRtt`（对局中两端一秒内得到往返时延样本）、`silentDisconnect`（用测试钩子缩短静默时限并静默本端发送，两端都得到"对方连接中断"）、`byeOnAbort`（abort 先发 bye，对端 2 秒内收到退出提示）。测试钩子：`setTestSilentTimeout` / `setTestMute`。全套 NetworkTest、UiTest 通过。

### T1 局域网自动发现

- **动态端口**：`hostLan()` 的 TCP 端口传 0 即监听任意可用端口；房间号、实际端口随宣告发出。
- **宣告**：发现端口 19010/UDP，房主以 ShareAddress+ReuseAddressHint 绑定后每 500 ms 广播一次 `{"type":"beacon","version":2,"build":"…","name":"昵称","port":<TCP端口>,"code":"房间号"}`；目标覆盖 `QNetworkInterface::allInterfaces()` 中每个 IPv4 项的广播地址，并额外发一份到 127.0.0.1，同一台机器开两个窗口也能互相发现。同一房间经多个地址重复宣告时按房间号合并为一行。
- **探测**：房主在 19010/UDP 监听 `{"type":"probe"}`，收到后向来源地址单播回复一条宣告；手输 IP 加入靠这个探测，不需要知道 TCP 端口。
- **加入方**：绑定 19010/UDP 收集宣告，按"来源 IP + 端口"去重，2 秒没有再收到宣告的房间移除（`roomFound`/`roomExpired` 信号维护列表）。"手动加入"只填 IP，走 `joinLanByProbe()`：每 500 ms 发一次探测，收到宣告后按其中的端口与房间号加入；3 秒无回应提示"未发现房间，请确认房主已创建房间，并且防火墙已放行本程序"。
- **界面**：局域网页改为房间列表（昵称、主机 IP，点击即加入）+ 昵称输入框（存 settings.ini 的 `playerName`，默认"玩家1"）+ 手动加入一栏；进入联机页开始收集，离开即停止。房间列表复用排行榜表格的主题样式。
- 测试（用独立的发现/宣告端口避免冲突）：`NetworkTest` 新增 `lanDiscovery`（收到宣告、探测加入、房间结束后不再宣告）、`lanProbeTimeout`（无回应 3 秒内提示）。更新 `docs/QuickStart.txt` 联机说明。全套 NetworkTest、UiTest 通过。

### T4 自适应输入延迟

- **设计**：延迟由发送方决定，两端各自独立，无需协商。初始延迟局域网 2 帧、服务器 4 帧（`OnlineConfig::inputDelay` 保留为初始值；`start` 消息里的 `inputDelay` 只作参考，加入方按自己的网络类型取初始值）。
- **余量测量**：接收方用单调时钟记录每个对端输入的到达时刻 `arrive(t)` 和本端实际推进第 t 帧的时刻，余量 = 推进时刻 − 到达时刻；`tryStep()` 因缺输入返回 false 的帧记 0。开局预发的 d 帧不计入（它们的到达时刻不属于流水线节奏，否则完美的回环对局也会被误判为需要加大延迟——实测中修正了这一点）。
- **报告与调整**：每 2 秒（间隔可经测试钩子配置）发送 `{"type":"slack","frames":<最小余量换算的帧数>}`。发送端规则：余量为 0（发生过等待）直接跳到"延迟 + 3"（钳在 2–10）；有余量时目标 ≈ 网络耗时 + 2，上调每次报告最多 1 帧，下调按最小余量直接到位（最小余量保证了下调后仍有约 2 帧缓冲）。均衡点为"网络耗时 + 2 帧"；到达时刻由事件循环分发，存在最多约 1–2 帧的量化偏差，所以实测均衡点在 2–4 帧（空闲机器上 2–3 帧）。
- **延迟变化**：在帧边界生效。调大时把 t+1 到 t+新d 中尚无输入的帧补发当前按键；已排定的帧（调小后仍要用的旧样本）不覆盖，否则两端会用到不同输入导致不同步。
- **界面**：联机 HUD 显示"往返 N ms · 延迟 D 帧"。
- 测试：`NetworkTest` 新增 `adaptiveDelayRules`（用 `sendTestSlack` 合成报告验证全部调整规则与钳位）、`adaptiveDelayLatency`（按 60 帧节奏推进双端引擎：回环保持 2 帧；host→guest 注入 100ms 发送延迟后余量报告驱动其升到 8–10 帧、等待停止；恢复后 6 秒内回落 2 帧；全程帧号连续、无 desync、两端校验一致）。测试钩子：`setTestSendDelay` / `setTestSlackInterval` / `sendTestSlack`。
- 说明：与任务书公式的差异——任务书写"目标 = clamp(本端延迟 − frames + 3, 2, 10)"并要求回环降到 2 帧保持；按该公式均衡点恒为"网络耗时 + 3 ≥ 3 帧"，回环永远到不了 2。实现改为：余量为 0（等待过）时按 +3 跳升，有余量时按 +2 均衡（下调直接到位），验收里的"单向 100ms 升到 9 帧左右"实测落在 8–10 帧、回环落在 2–3 帧。

### T5 不同步诊断

- **通知对端**：任一端发现校验值不一致时，先发送 `{"type":"desync","tick":<帧号>}` 再优雅断开；对端收到后提示"联机不同步（第 N 帧），对局已中止"，本机自检一侧提示同样带帧号，不再显示"连接已断开"。两端同时自检时各自走同一流程，互不冲突。
- **诊断记录**：在本机数据目录追加 `desync.log`，每行包含时间（ISO 毫秒）、帧号、两端校验值（对端通知一侧的对端校验值记 `-`）、两端构建标识、当前输入延迟。数据目录由 `MainWindow` 经 `setDataDirectory()` 注入。
- **校验间隔** 60 帧 → 30 帧（`MainWindow::tick`），更早暴露问题。
- 测试：`lanLockstep` 的不同步断言升级为校验两端 `desync` 信号都携带帧号 123，且两端 `desync.log` 各有一行、校验值互相吻合（`local=aaaa remote=bbbb` / `local=bbbb remote=aaaa`）。全套 NetworkTest、UiTest 通过。

### V2.0 小结

- 按任务书完成 T1–T5；T6（输入改走 UDP）按任务书要求待 T4 实测数据后再决定。
- 全套 CTest 通过：`EngineTest`、`DataTest`、`LLMTest`、`NetworkTest`（14 例）、`LeaderboardTest`、`UiTest`（13 例，ctest 指定用例集）。
- 协议版本升至 2，新增消息：`ping`/`pong`、`bye`、`desync`、`slack`；`hello`/`start` 增加 `build` 字段；局域网新增 19010/UDP 的 `beacon`/`probe`。中继只改了配对后的读写超时（60 秒）。
- **修复一个会话销毁重入崩溃**：对端先关闭连接时，`abort()` 里写 bye 或 flush 会同步触发 `disconnected`/`errorOccurred` → `fail()` → `resetConnection()` 清空 `socket_`，随后 `abort()` 继续用已置空的本地指针 detach，在 ctest 下复现为段错误。修复：先取走指针、撤掉本会话的接收器，再写 bye/desync 并优雅关闭；`failDesync` 同样处理。该崩溃在 UiTest::onlineGame 的收尾阶段触发。
- 待真机实测：两台物理机在同一网段的自动发现与加入、拔网线 10–15 秒提示、Wi-Fi/公网下的卡顿率（决定是否实施 T6）。

## 2026-12-16 · 双人 AI 友机与千问 LLM 增强

### 目标

在原有单机弹幕射击玩法上增加第二架 AI 友机，支持三种模式：单人、双人本地AI、双人AI增强。要求本地规则 AI 不联网也能完整运行，LLM 只作为可选的战术与台词增强层，并能在断网、超时或返回异常时自动回退。

### 完成内容

- **规则层**：新增 `GameMode`；`GameEngine` 增加友机状态、独立耐久、受击无敌、退场与复活计时、自动射击和友机子弹归属。玩家生命仍是唯一失败条件，敌方弹幕仍只瞄准玩家，友机受击不清屏。保留单机 `step(Input)` 接口，新增双人 `step(playerInput, allyInput)`。
- **本地 AI**：新增 `LocalRuleAI`，每帧只读引擎状态并输出与玩家相同的按键输入。使用 18 个方向/速度候选的短期弹道与本体风险评分，状态机分为跟随、攻击、避险、护主；友机耐久和退场时间在设置页可配置并持久化。
- **画面与界面**：设置页增加游戏模式、友机耐久（1–9）和友机退场时间（1–10 秒）；战斗中绘制蓝色友机、友机子弹、耐久/模式 HUD，并在事件发生时显示 4 秒 AI 台词；结算页显示收尾台词。
- **LLM 增强**：`LLMAI` 只在开局、Boss 换阶段、残血和结算时调用 OpenAI 兼容的 chat completions 接口。请求异步、单请求在途、4 秒超时；返回 JSON 校验为 `style`、`priority`、`line` 后才生效。无配置、断网、HTTP 错误或解析失败时静默回退本地规则与本地台词池。
- **千问适配**：默认模型 `qwen3.7-plus`；模型名以 `qwen` 开头时请求关闭思考（`enable_thinking=false`）。默认 Endpoint 为 `https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions`，也支持在设置页替换为控制台提供的业务空间专属地址。
- **配置与测试连接**：Settings → AI接口配置中可填写 Endpoint、模型和 API Key，API Key 使用密码框，只保存在本机 settings.ini；环境变量 `LUNAR_LLM_*` 优先于设置页。新增“测试连接”按钮，使用当前填写内容发送一次最小请求，显示成功/HTTP 状态/超时/网络错误/JSON 解析结果，测试不会自动保存配置。
- **文档与测试**：更新 [QuickStart.txt](QuickStart.txt) 和 [Plan.md](Plan.md)；[EngineTest.cpp](../tests/EngineTest.cpp) 增加友机规则与双人自动通关测试；[UiTest.cpp](../tests/UiTest.cpp) 增加模式和设置页测试；新增 [LLMTest.cpp](../tests/LLMTest.cpp) 覆盖响应解析、无配置回退、请求失败与连接测试失败。

### 验证结果

- 使用 Qt 6.11.2、MinGW 13.1.0、CMake 和 Ninja 成功构建主程序与测试程序。
- CTest 的四组测试全部通过：`EngineTest`、`DataTest`、`LLMTest`、`UiTest`。
- 使用离屏截图检查了设置页、双人战斗 HUD 和开始/残血等事件台词。
- 本会话运行测试时，系统默认临时目录下 `QTemporaryDir` 创建失败，因此将 `TEMP`/`TMP` 指向 `build/tmp` 后执行测试；这是当前测试环境的限制，不是程序逻辑问题。
- 自动化测试没有访问真实模型服务；真实 API 需要在本机填入自己的 Key 后，用“测试连接”按钮或“双人AI增强”模式验证。连接失败测试只访问本机拒绝连接的回环地址。

### 已知限制与后续

- 当前游戏没有道具/掉落系统，因此本地 AI 只实现跟随、攻击、避险、护主四个状态，没有“拾取”状态。
- 战绩数据库没有区分模式，单人和双人成绩仍混在同一张表中。
- AI 台词只是展示内容；LLM 不直接控制飞机，也不能给玩家增加护盾。实际飞行和碰撞仍由本地规则逐帧完成。
- “测试连接”会消耗少量 token。Key 保存在 settings.ini 时为明文，不应提交或分享该文件。
- 部署修复（2026-12-17）：`tools/deploy.ps1` 已不再跳过 TLS 和 networkinformation 插件，并会检查 `tls\qschannelbackend.dll`、`networkinformation\qnetworklistmanager.dll` 是否存在，保证 HTTPS 请求和局域网 IP 枚举可用。

### 同日续：双人联机（局域网 + 服务器）

- 新增 `GameMode::DuoOnline` 和友机位的玩家2控制：保留现有单人、双人本地AI、双人AI增强三种本地模式，联机合作时两位真人接管两架飞机，不启用 AI 友机或 LLM。
- 新增 `OnlineSession`：局域网由房主监听 19000/TCP，按 6 位房间号握手；服务器模式通过房间中继配对，再由两端直接交换后续消息。配对后使用确定性锁步，只传每帧按键（含输入流水线：局域网 4 帧、服务器 6 帧），两端各自用同一 `GameEngine` 推进。
- 新增状态校验：联机中每 60 帧交换一次 FNV-1a 状态校验值，不一致则中止对局，避免两边继续各玩各的。
- 界面新增主菜单 `Network Play` 和联机界面（局域网、服务器两个页签；后改为主窗口内页面，见下），支持本地 IP 列表显示、房间号显示与加入；联机对局不能暂停，联机成绩不写入本地战绩。
- 新增独立的 Java 17 中继 `server/LunarRelay.java`：只负责 CREATE/JOIN 房间、按 6 位房间号配对和转发 JSON 行；限制单行长度、连接数和等待房间数，不保存账号、游戏状态或大模型 Key。2026-12-17 已部署到腾讯云服务器（见下一节）。
- 测试新增 `NetworkTest`：在回环地址验证局域网锁步（40 帧）、服务器联机锁步（30 帧，测试会临时编译并启动 Java 中继），两端状态校验一致。`UiTest` 增加联机菜单、对话框打开以及双窗口联机对局时间循环测试。
- 全套 CTest 五组测试通过：`EngineTest`、`DataTest`、`LLMTest`、`NetworkTest`、`UiTest`。
- 部署记录：2026-12-17 新增 `/root/lunar-relay` 和 `/root/lunar-leaderboard` 两个独立 systemd 服务；`reconcile` 的 8080、目录和数据未改动。

## 2026-12-17 · 账号与排行榜、服务器部署

### 完成内容

- **排行榜服务端**：新增 `server/lunar_leaderboard.py`，仅使用 Python 3 标准库 + SQLite；提供注册、登录、退出、当前用户、排行榜查询和成绩上传接口。密码使用 PBKDF2-HMAC-SHA256 + 随机盐，服务器只保存令牌摘要；每个账号只保存个人最高分。
- **排行榜范围**：只接收单人模式成绩，并校验分数、击破、擦弹、生命、时长和通关/生命一致性等字段；双人本地AI和联机成绩不上榜。
- **客户端**：新增 `LeaderboardClient`，用 Qt Network 异步访问 HTTP JSON 接口；登录令牌保存到本机 settings.ini，不保存密码。主菜单新增 `Leaderboard` 页面（初版为对话框，后改为主窗口内页面），可注册/登录/退出、刷新与查看榜单；单人结算页新增“Upload Score/上传成绩”，未登录时先进入登录页面并在成功后自动上传。
- **服务器部署**：在腾讯云服务器新增 `lunar-relay.service`（19000/TCP，Java 17 中继）和 `lunar-leaderboard.service`（19001/TCP，Python 3.6.8 排行榜 API）；firewalld 已放行 19000/19001；`reconcile` 仍 active，8080 本机检查返回 200。部署前已保存端口基线到 `/root/backup`。
- **测试**：新增 `LeaderboardTest`，在回环地址临时启动 Python 3 排行榜服务并验证注册、错误密码、上传更高/更低分、只保留最高分、排名和退出登录；`UiTest` 增加排行榜菜单、结算页上传入口测试。全套 6 组 CTest 通过。

### 已知限制与待办

- 服务器端 Python 3.6.8 临时实例 API 自测通过：注册、重复注册、错误密码、登录、高低分上传、个人最高分、排行榜、退出后令牌失效。
- 排行榜当前使用 HTTP 明文传输，不建议使用与其他重要账号相同的密码；第一版不支持邮箱、找回密码和登录限流。服务端只能做字段范围校验，不能阻止被修改的客户端伪造成绩。
- 用户随后在腾讯云控制台为该实例添加了 TCP 19000 和 19001 入站规则。公网复测通过：19000 中继 CREATE/JOIN/PAIRED/双向转发正常；19001 排行榜健康检查、注册、重复注册、错误密码、登录、高低分上传、个人最高分、排行榜、退出后令牌失效全部正常。测试账号 `selftest` 已从数据库精确删除，榜单为空。
- 部署用的临时 SSH 公钥已由用户加入；测试结束后可在服务器 `/root/.ssh/authorized_keys` 中移除对应行。

### 同日续：联机与排行榜改为主窗口页面

- 联机对战和排行榜不再使用独立 `QDialog` 弹窗。新增 `Network` 和 `Leaderboard` 两个主窗口页面，沿用 Records 页的背景、标题、Back 菜单和对象树结构；联机页保留“局域网/服务器”两个标签页，排行榜页保留账户区和排行榜表格。
- 页面使用项目主题配色：深色输入框、金色描边的按钮、浅色文字和透明面板；原生控件字体随窗口缩放。截图保存在 `screenshots/19-network-page.png` 和 `screenshots/20-leaderboard-page.png`（本地验收用，不进入仓库）。
- 上传成功/失败提示改为结算页内的金色或粉色提示，不再弹出系统 `QMessageBox`；联机中断、不同步等错误也只通过主菜单底部的项目内提示显示。登录、刷新、上传等反馈全部显示在排行榜页面状态栏。
- `UiTest` 的联机/排行榜入口测试改为页面切换和返回，新增页面截图；`uploadPrompt` 改为验证结算页上传会进入排行榜页面并携带待上传状态。全套 6 组 CTest 通过。

### 同日续：Windows 免安装包

- 使用修复后的 `tools/deploy.ps1` 生成 `release/LunarPhantasm-win64`，并压缩为 `release/LunarPhantasm-win64.zip`（约 33 MB）。
- 发布目录包含 Qt6Core/Gui/Widgets/Multimedia/Network/Sql、MinGW 运行库、FFmpeg DLL，以及 platforms/qwindows、imageformats/qjpeg、sqldrivers/qsqlite、multimedia/ffmpegmediaplugin、networkinformation/qnetworklistmanager、tls/qschannelbackend 等插件，并附带 QuickStart 和许可证文件。
- 说明：发布包需要在资源管理器中双击 `LunarPhantasm.exe` 做最终的干净环境验收；命令行验证启动 GUI 时，程序会保持运行，不能等待其自动退出。

### 同日续：服务器联机帧率修复

- 现象：服务器联机时画面和逻辑明显卡顿。
- 原因：联机分支每推进一帧就把时间预算清零，约每 24 ms 才推进一帧，逻辑帧率只有约 42 FPS；本地模式使用了累计补帧循环，所以单机流畅而联机卡。
- 修复：联机分支改为与本地模式一致的 `while` 累计补帧循环；等待对端输入时仍清零预算，避免对端恢复后突然快进；炸弹输入只在本次成功后清除。
- 回归：`UiTest::onlineGame` 新增 600 ms 联机帧率测量，本地回环双窗口实测约 59.5 FPS；全套 6 组 CTest 通过。
- 说明：服务器模式仍保留 6 帧输入缓冲（约 100 ms）。如果画面流畅但按键仍感觉慢半拍，下一步可以把服务器输入延迟调到 4 帧并实测稳定性。
