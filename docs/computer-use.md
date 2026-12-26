# VoiceChat · computer-use（屏幕操作 + 画圈批注 + 双工插话）

> **第 12 轮更新（2026-12-26）**：坐标基准改为「发给模型的 1280×720 截图精确像素」，下一帧截图回标红色圆环+十字（上一步落点）；`label` 支持 `bg/size/align` 自动换行夹边、`marker` 半透明、`line/underline/stroke` 别名、中文弯引号解析；settle 180ms、事件驱动 `wait`；语音暂停/恢复在 ASR partial 阶段即触发。四类自检 **54 / 6 / 27 / 8 全 PASS**。开源对比结论见 `evindence/开源对比结论.md`。下文第 3、4、7、8、9 节已按本轮更新，其余历史段落中的「47 项 / 归一化」为旧口径。

参考开源项目 **MiniSkydive**（`MiG-NJU/MiniSkydive`，Apache-2.0，已 clone 到 `<MiniSkydive源码目录>`）
的 Windows 执行器 / 动作 DSL / 透明叠加层语义，在 Qt6 工程 VoiceChat 里用纯 C++ 实现的一套最小可用的
**computer-use loop**，并与已有的「语音双工（免提唤醒 + barge-in 打断）」打通。

相关开源参考（NX-KV AI 组内有主篇 ref）：MiniSkydive / freefall / opensky / DeskDive / skyphone。

## 1. 一条任务的生命周期

```
用户消息/语音（勾选「屏幕操作」）
   │
   ▼
ComputerUseLoop::startTask(task)
   ├─ 建会话目录 runs/<yyyyMMdd-HHmmss>/{history.txt, events.jsonl, frames/}（同秒重名自动加 -2/-3 后缀）
   ├─ messages = [system(DSL 说明), user(task)]
   └─ nextStep()
         ├─ ScreenCapture::grabPhysicalDesktop()   物理像素 GDI BitBlt（批注层被 WDA_EXCLUDEFROMCAPTURE 排除）
         ├─ frames/seq_NNNN.jpg 落盘 + events: shot + emit previewReady(截屏+批注合成图) → 主界面实时预览
         ├─ 组 vision user 消息：[{type:text}, {type:image_url, data:image/jpeg;base64,...}]
         ├─ OpenAIChatClient::sendChat(messages)   SSE 流式
         │     └─ delta(片段) → 半行缓冲 → 出现 \n 就解析并「边吐边执行」
         │           ActionDsl::parseLine → circle/click/type/label/... → 执行 → events: action.result
         ├─ finished(full) → 记录 model.reply；若 done/escalate 则 finish()；
         │     若处于软暂停 → 停住（不进入下一步，等 softPause(false) 重启计时器）；
         │     否则等 settle_ms 后 nextStep()（再截一张「复核」图，进入下一步）
         └─ 达到 max_steps 或模型没给动作 → finish(false, 原因) → 批注停留 2s 后自动清除并隐藏批注层
   │
   ▼
finished(ok, summary) → 主界面写入聊天 + 动作日志 + 状态栏（`say` 行会走 TTS 朗读）
```

## 2. 模块与参考来源

| VoiceChat 文件 | 作用 | 参考（MiniSkydive） |
| --- | --- | --- |
| `src/ScreenCapture.h/.cpp` | DPI 感知（Per-Monitor V2）、虚拟桌面物理像素矩形、GDI `GetDC(0)`+`CreateDIBSection`(top-down)+`BitBlt(SRCCOPY｜CAPTUREBLT)` 截屏、长边≤1280/JPEG 65 | `actions/windows_executor.py` 的 `enable_windows_dpi_awareness` / `WindowsExecutor.capture` |
| `src/WindowsInput.h/.cpp` | `SendInput` 鼠标绝对坐标（虚拟桌面 0..65535）、`MOUSEEVENTF_WHEEL/HWHEEL`、`KEYEVENTF_UNICODE` 文本注入、热键按下/反序抬起、`ShellExecuteW` open_app/open_url、**UIPI 前置检测**（目标窗口完整性级别 > 本进程时提前报错而不是静默失败）、合成事件打 `0x534B5944`("SKYD") 标记 | 同上：`move_abs` / `click` / `drag` / `scroll` / `type_text` / `press_keys` / `open_app` / `open_url` / `check_windows_uipi_target` / `WINDOWS_APP_ALIASES` |
| `src/ScreenOverlay.h/.cpp` | 覆盖整个虚拟桌面的透明无边框顶窗：`Qt::WindowTransparentForInput` + `WS_EX_TRANSPARENT`（点击穿透）、`WS_EX_NOACTIVATE`（不抢焦点）、`SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE)`（批注不进截图）；circle / ellipse / pen / marker / label / caption / clear，`ttl` 到期自动消失；形状用物理像素存储、绘制时映射到控件逻辑坐标；`static compositeOnto(物理截屏, overlay)` 把当前批注画到截屏上（界面实时预览与证据图共用同一实现） | 透明叠加层 `pen/marker/circle/ellipse/label/caption/clear` + `{color,bg,ttl,width,segments,angle}` 选项、`_INK_COLORS` 色表 |
| `src/ActionDsl.h/.cpp` | 逐行命令解析（一行一条，支持 `"带空格的引号文本"` 与 `key=value` 选项）、0..1000 归一化坐标、内置给模型的 DSL 说明 `promptText()` | `actions/parser.py` 的 verb 表与 `agent/prompts.py` 的 FAST_ACTION 提示 |
| `src/ComputerUseLoop.h/.cpp` | 状态机 + 流式逐行执行 + 一次一步 + 软暂停/插话 + 自己的 `OpenAIChatClient` + 会话落盘；**暂停保持**（暂停中不进入下一步、不继续请求模型；纯批注与 `say` 立即生效，**输入类动作与 `done/escalate` 都排队**到恢复后按序补执行）；**解析纠错重试**（一步里全是解析失败的行 → 把错误写回上下文让模型重试 1 次，`action.parse_retry`）；**批注生命周期**（`finish/stopTask` 后延迟 2s `clearAll()+hide()`，`startTask` 先清旧批注，延迟回调用 epoch 守卫）；`OpenAIChatClient` 带 **120s 超时 + 瞬时网络错误自动重试 1 次**（`retrying` → `model.retry` 事件）；信号 `taskStarted / stepStarted / previewReady / actionExecuted / assistantSpeech / pausedChanged / statusChanged / finished` 驱动界面与悬浮窗：实时预览、进度条、暂停按钮、彩色日志 | `agent` loop：流式解析、逐动作执行、`set_soft_pause`、`inject`、HUD-excluded 截图 |
| `src/HudWindow.h/.cpp` | **桌面悬浮窗 HUD**（Skydive 式「悬浮窗即工作台」）：无边框置顶半透明圆角面板，`WDA_EXCLUDEFROMCAPTURE` 不进模型截图；顶栏（Logo/状态灯/「屏幕」开关/`暂停|继续`/`设置`/折叠 `–/+`/收起 `×`，可拖动、双击折叠）；圆角对话气泡（用户右靛蓝 / AI 左浅色 / 流式 `▍` / 出错与中止警示色；`bubblesFit()` 防裁切）；任务卡（任务名、`第 N / M 步`、进度条、截屏+批注缩略图、步骤时间线 `成功/失败/任务完成`、停止）；输入行（回车发送/插话）；底部麦克风圆按钮（长按/点击跟随 `m_talkStyle`，录音变红显示「停」，免提显示「免」）、免提开关、主窗口按钮；位置记忆只写 `[hud] x/y`；**UI 不使用 emoji** | Skydive 的悬浮球/悬浮窗形态 + 评审建议 |
| `src/CuSelfTest.h/.cpp` | `--cu-selftest`（离线 mock 模型回复）、`--cu-net-selftest`（真实 HTTP + `tools/chatprobe/mock_cu_server.py` 当视觉模型）、`--cu-ui-selftest`（真实 `MainWindow`：env 钩子勾选「屏幕操作」→ `submitText()` → 真实 HTTP → 校验实时预览/进度条/默认最大步数 50/暂停按钮/彩色日志/聊天区/会话存储/全局 Esc 热键/悬浮窗 HUD 11 项）；`--cu-live-selftest`（**真实视觉模型联网** 8 项：真 loop + 真 OpenAIChatClient + 真模型，模型自己看整屏截图算归一化坐标并输出 circle/click/label/done；key 走 `VOICECHAT_LLM_APIKEY`）；离线 47 项 / HTTP 6 项 / GUI 27 项 / live 8 项 | MiniSkydive 的 `fake.py` decider 思路 |
| `src/MainWindow.h/.cpp` | 双栏卡片式界面：左「对话」卡片（通栏圆角对话行、圆角输入框、说话/发送/免提）；右「屏幕操作 · COMPUTER-USE」工作台（启用开关 `cuCheck`、**实时预览 `cuPreview`**、步数进度条 `cuProgress` + 步数标签 `cuStepLabel`、**暂停/继续 `cuPauseBtn`**、停止 `stopBtn`、**彩色动作日志 `cuLog`（无 emoji：成功/失败/任务/结束/播报）**、**打开会话目录 `cuOpenBtn`**）；标题栏「悬浮窗」按钮；**全局 Esc 急停**（任务期间 `RegisterHotKey` 注册，切到其他窗口也生效，结束注销）；免提/VAD 与 loop 联动（barge-in → `softPause`，说完识别 → `injectUserMessage` + 恢复）；持有 `HudWindow` 并把状态/对话/loop 事件全量同步过去（`syncHud()/syncHudConversation()`），勾选「屏幕操作」= 自动弹出悬浮窗；设置页含视觉模型快捷填充/测试视觉能力/**屏幕操作最大步数（默认 50，可改 1–500，写入 `computer_use/max_steps`，立即生效）** | — |

## 3. 动作 DSL（模型只输出这些行）

坐标一律是**发给模型的截图精确像素整数**（长边 ≤1280；1920×1080 桌面 → 模型图 1280×720，X 0..1279、Y 0..719，左上 (0,0)），由 `toPhysical()` 按闭区间映射到虚拟桌面物理像素：
`px = vx + round(x/(modelW-1) * (physW-1))`（同 MiniSkydive `map_windows_coords`；禁止 0..1000 归一化/百分比）。
每步发给模型的文本写明当前截图分辨率，且下一帧截图右上/落点处叠加**红色圆环+十字**标出上一步指针实际位置，供模型纠偏。

```
say "对用户说的话"                          → TTS 朗读 + 写入聊天
move X Y | click X Y [left|right|middle] | double_click X Y | right_click X Y
drag X1 Y1 X2 Y2 | scroll X Y DX DY          （DX/DY 为像素；DY>0 向下滚）
type "文本"                                  （KEYEVENTF_UNICODE，中文可用；也认中文弯引号 “…”）
press KEY | hotkey KEY+KEY                  （enter/esc/tab/space/backspace/delete/方向键/f1-f12/ctrl/shift/alt/win…）
open_app "记事本" | open_url "https://..."   （别名：记事本/计算器/画图/资源管理器/cmd/powershell/终端/设置）
wait MS                                      （0..10000ms；每 200ms 抓帧比较，屏幕变化 ≥1.2% 提前结束；语音插话/停止立即结束）
circle CX CY R [color=red] [width=5] [ttl=8000]       （R≈图标半宽+8..14px；圆形/方形图标）
ellipse CX CY RX RY [angle=0] [color=red] [width=5]   （矩形/长条目标：RX/RY≈半宽/半高并贴合目标）
pen X1 Y1 X2 Y2 ... [color=red] [width=5]               （平滑有机曲线；2 点即直线；别名 line/underline/stroke）
marker X1 Y1 ... [color=amber] [width=18]               （半透明水彩高亮）
label X Y "文字" [color=white] [bg=on|off] [size=10..96] [align=left|center|right]
caption "字幕" | clear
done "总结" | escalate "原因" | noop
```

颜色：red green blue yellow orange violet white coral rose amber gold sky mint ink（或任意 `#RRGGBB`/Qt 颜色名）。
`label` 自动按屏宽 46% 换行、默认显示在锚点上方（放不下自动落到下方）、整体夹在屏幕内；`bg=off` 无底板带四向深色描边，`bg=on` 深色圆角底板。

## 4. 双工 / 打断（与语音链路联动）

| 场景 | 行为 |
| --- | --- |
| 免提模式（VAD 检测到开口）× loop 正在跑 | `onSpeechStarted` → `loop.softPause(true)`：本步新到的**输入类**动作进入 pending 队列不执行（`circle/label/say` 这类零输入批注仍立即显示）；本步回复结束后**停住不进入下一步**（settle 计时器被停掉，不继续截屏/请求模型），直到恢复 |
| 说完一句话（ASR final）× loop 正在跑 | `handleRecognized`：识别结果作为**插话** `injectUserMessage()`（追加 `[用户插话] ...` 进对话上下文），然后 `softPause(false)` → 按序 flush pending → 重启 settle 计时器 → 继续下一步（若此时模型回复还没到，等回复到达后按非暂停路径继续）。**第 12 轮**：ASR `partial` 阶段只要前缀命中「暂停/先暂停/停一下」（≤16 字）或暂停中命中「继续/恢复/接着/往下/continue/resume」（≤20 字），立即执行 `softPause`，不再等 VAD 说完或 final；`m_voiceCommandHandled` 防同一句重复触发；暂停中 final 为暂停词或已处理 partial 时保持暂停；Recognizing 时再次开口先 `abort()` 旧识别再重录。 |
| 说的是停止词（停/停止/停下/别动/取消/够了/结束…） | `stopTask("语音停止：xxx")`：`abort` 在飞请求、清空队列、落盘 `session.stop` |
| 点「停止屏幕任务」/ 取消勾选「屏幕操作」/ 按 **Esc（全局热键，任务期间切到别的窗口也生效）** / UI 工作台的「暂停」按钮 / 悬浮窗的停止·暂停按钮 / 说「停止/别动/取消…」 | 停止 → `stopTask`（批注停留 2s 后自动清除并隐藏批注层）；「暂停/继续」→ `softPause(!paused())`，与语音打断共用同一个开关 |

> 全局 Esc 的实现：`MainWindow.h` 内 `GlobalEscHotkey`（`QAbstractNativeEventFilter` + `RegisterHotKey(nullptr, 0x5643, MOD_NOREPEAT, VK_ESCAPE)`），`taskStarted` 时注册、`finished` 时注销，`nativeEventFilter` 收到 `WM_HOTKEY(0x5643)` 调 `stopTask("Esc 全局急停")`；同时保留窗口内 Esc QShortcut（空闲时停朗读）。同一进程同一热键只注册一次，若被其它程序占用会在 `cuHint` 状态里提示注册失败。
| loop 的 `say` 行 | `onLoopSpeech`：写聊天 + （勾选朗读时）TTS，播报期间 VAD 门限 ×2.5 防自激；播完回到监听 |

## 5. 会话存储（内部会话存储设计）

每次任务一个目录：`<exe>/runs/<yyyyMMdd-HHmmss>/`（可经 `ComputerUseLoop::setRunsRoot()` 改根目录；`--cu-net-selftest` 用 `runs-net/`，`--cu-ui-selftest` 保持 `runs/`）；同一秒内启动两场任务时第二个目录自动加 `-2`、`-3` 后缀（`startTask` 检测目录已存在）。

| 文件 | 内容 |
| --- | --- |
| `history.txt` | 人类可读时间线：`[HH:mm:ss.zzz] 任务: … / circle … -> ok … / say: … / done: … / 结束: …` |
| `events.jsonl` | 机器可读事件流，一行一个 JSON：`{seq, ts(ms), kind, …}`，kind ∈ `session.start / shot / model.request / model.retry / model.reply / model.failed / action.parsed / action.queued / action.result / action.terminal / action.parse_error / input.injected / pause / resume / interject / session.stop / session.end` |
| `frames/seq_0001.jpg …` | 每一步落盘的全分辨率物理桌面截图（1920×1080 JPEG q80，截的是物理桌面，批注层被系统排除）；**送给模型的是同一帧另编码的长边 ≤1280、质量 65 的 JPEG**（`ScreenCapture::toJpegForModel(frame, 1280, 65)`，events 的 `model.request.jpeg_bytes` 记录的是它的大小） |

事件里有：屏幕尺寸、desktop 原点、每步送给模型的 JPEG 字节数、每条动作的解析/注入结果、暂停/恢复/插话、模型请求重试（`model.retry`，含 `attempt` 与 `reason`）、结束原因与步数统计。
`events.jsonl` 只记录到 `session.end` 为止；任务结束后批注的自动清除是界面行为，不写事件（会话文件在任务结束时就定型）。
（这一设计与 DeskDive `docs/session-events.md` 的事件流 + 游标思路同源，只是精简为「一次任务一个目录、JSONL 追加写」。）

## 6. 主界面工作台（2026-12-26 第 4 轮 UI/UX 重做）

窗口 1060×720（最小 900×600），浅灰蓝底 + 白色圆角卡片：顶部标题 + 胶囊徽标「Skydive 式语音双工 · Computer-Use」，右侧「悬浮窗」按钮（随时显示/收起 HUD）；左「对话」卡片（清空对话 / 设置，通栏圆角对话行（用户靛蓝右侧 / AI 浅色左侧 / 错误红色，带角色图标和时间），圆角输入框，说话 / 发送 / 朗读回答 / 免提模式）；右「屏幕操作 · COMPUTER-USE」工作台：

| 控件 | objectName | 行为 |
| --- | --- | --- |
| 启用开关 | `cuCheck` | 勾选后发消息走 `startComputerUseTask()`；不勾就停止任务 |
| 暂停 / 继续 | `cuPauseBtn` | `loop.softPause(!loop.paused())`（与语音插话的软暂停是同一个开关）；空闲时禁用，运行中显示「暂停」/「继续」 |
| 停止 | `stopBtn` | `loop.stopTask("用户点击停止")`；Esc 全局急停（任务期间任意窗口生效） |
| 实时预览 | `cuPreview` | 最近一帧「截屏 + 批注」合成图（`ScreenOverlay::compositeOnto()` → `previewReady` 信号 → `updateCuPreview()` 按 `contentsRect()*dpr` KeepAspectRatio 缩放，`resizeEvent` 时重算）；占位文字「实时预览（截屏 + 批注）\n勾选上方开关后，发送一条消息即可开始」 |
| 进度条 + 步数标签 | `cuProgress` / `cuStepLabel` | 当前步 / `max_steps`；结束显示「已完成 · 共 N 步」或「已停止 · 共 N 步」，`finished` 时进度条停在 `loop.step()` |
| 动作日志 | `cuLog` | 深色圆角 `QPlainTextEdit`，`appendHtml()` 着色（无 emoji）：`成功` 绿 / `失败` 红 / `──` 灰分隔 / `任务` 靛蓝 / `播报` 紫 / `结束` 绿或琥珀 |
| 打开会话目录 | `cuOpenBtn` | `QDesktopServices::openUrl` 打开 `appDir/runs` |
| 状态栏 | `statusBar` | `statusChanged` 的最后一条 |

底部提示「Esc 全局急停（任务期间生效）· 说话可打断/插话」。

### 6.1 悬浮窗 HUD（2026-12-26 第 8 轮，Skydive 式「悬浮窗即工作台」）

`src/HudWindow.h/.cpp`：`Qt::Window | FramelessWindowHint | WindowStaysOnTopHint | Tool`，`WA_TranslucentBackground` + `WA_ShowWithoutActivating`，固定宽 432（逻辑像素），高度随内容伸缩（空闲 440，最长对话区封顶后滚动）；`showEvent` 里 `SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE)`。开启方式：勾选「屏幕操作」（= 进入悬浮窗模式，HUD 自动弹出）、标题栏「悬浮窗」按钮、或 `VoiceChat.exe --hud`（启动即弹 HUD，主窗口最小化待命）。

| 区域 | objectName | 行为 |
| --- | --- | --- |
| 顶栏（拖动/双击折叠） | `hudTitleBar` | 渐变 Logo「V」+ `VoiceChat` + 相位点与短语（就绪/待唤醒/正在听…/识别中…/思考中…/播报中…/屏幕操作中/已暂停/出错了）；右侧 `hudCuBtn`「屏幕」（= 主窗口 `cuCheck`，选中橙色）、`hudPauseBtn`「暂停/继续」、`hudSettingsBtn`「设置」、`hudCollapseBtn`「–/+」、`hudCloseBtn`「×」 |
| 对话气泡 | `hudChatArea` | `QScrollArea` + `QVBoxLayout`；用户靛蓝圆角右对齐、AI 浅色圆角左对齐、报错/中止红底、思考中占位；流式末尾带 `▍`；与主窗口 `renderChat()` 同源镜像（`syncHudConversation()`） |
| 任务卡 | `hudTaskCard` | 首次下发屏幕任务后显示：任务名（省略号）、`hudTaskStepLabel`「第 N / M 步」或「已完成 · 共 N 步」/「已中止」、`hudStopBtn`「停止」（任务中才可用）、`hudProgress`、`hudPreview` 112×63 缩略图（截屏+批注合成图）、`hudSteps` 步骤时间线（`pushAction/pushResult`） |
| 输入行 | `hudInput` | 回车 → `textSubmitted`：loop 运行中 = 插话（`injectUserMessage + softPause(false)`），空闲 = `submitText` 正常对话/发任务 |
| 底部 | `hudMicBtn` / `hudHandsfreeBtn` / `hudMainBtn` | 46×46 圆形渐变麦克风（长按/点击跟随主窗口说话方式，录音时红底显示「停」，免提时常听禁用显示「免」，空闲显示「麦」）；`免提` checkable；`主窗口` 唤起主窗口 |
| 位置记忆 | — | 只有用户真的拖动过顶栏松手才写 `config.ini` 的 `[hud] x/y`；启动时 `placeDefault()` 贴主屏右上（逻辑 1086,48 @1536 宽屏），`ensureOnScreen()` 防出屏 |

自检覆盖 11 项（见 §9 `ui.hud_*`），效果图 `evindence/e2e/ui_hud.png`（空闲形态）与 `evindence/e2e/ui_hud_handsfree.png`（免提常听免唤醒形态）。

**悬浮窗 = 全语音工作模式（不需要唤醒词）**：`showHud()` 末尾调用 `MainWindow::enterHudVoiceMode()`——非自检（`VOICECHAT_CU=1` 时不自动开麦）且百度语音已配置时自动 `setHandsfree(true)` 并置 `m_hudVoiceMode=true`：麦克风持续输入、HUD「免提」高亮、相位灯「正在听… / 思考中… / 播报中…」。该模式下 `m_inDialog` 恒为 true、不设 20 秒空闲退出，`handleRecognized()` 直接走 `m_hudVoiceMode` 分支——**任何一句话都不需要唤醒词，直接当问题/指令送模型**（若顺口带了「小乐」会自动去掉）；任务中开口由既有双工链路处理（`onSpeechStarted → softPause(true)`，识别后 `injectUserMessage + softPause(false)`，停止词 → `stopTask`，播报中开口 → 打断 TTS）。识别为空或 ASR 失败时若 loop 被软暂停会自动 `softPause(false)` 恢复，不会卡在暂停态。`hideHud()` 若处于免提则关闭常听并提示，避免隐藏状态下的麦克风。未配置百度语音时只提示不报错；在设置里填好凭据点确定后若悬浮窗开着会立刻 `enterHudVoiceMode()`。主窗口里手动勾选「免提模式」（不开悬浮窗）仍按原样需要「小乐」唤醒，并保留 20 秒退出对话。

**设置页辅助**（`openSettings()`）：新增「视觉模型快捷填充」下拉（SiliconFlow `deepseek-ai/DeepSeek-V4.1-Flash`（已实测）/ DeepSeek 官方 `deepseek-flash` / 通义 `qwen-vl-max` / 自定义）、「测试视觉能力」按钮——用当前填写的端点/模型/Key 实例化临时 `OpenAIChatClient`（30s 超时、不重试）发送一张 64×64 蓝橙双色 PNG（vision content：text + image_url data URL），成功显示「通过：模型能看图，回复：…」，失败显示「未通过：不支持图片或调用失败：…」，不写任何配置；以及 **「屏幕操作最大步数」`QSpinBox`（1–500，默认 50，步进 5）**，确定时写入 `computer_use/max_steps` 并立刻 `m_loop->setMaxSteps()`。

## 7. 与主界面的接入点

- `askModel()` 开头：若勾选「屏幕操作」→ 不进文本对话，改走 `startComputerUseTask(text)`（把 `m_llm` 的 endpoint/model/key 同步给 loop 自己的 `OpenAIChatClient`）。
- 免提模式下 loop 运行期间 `resumeListening()` 不再把状态改成「待唤醒」，而是提示「屏幕任务进行中：说话可打断/补充」；空闲计时器在 loop 运行时不退出对话态。
- 配置 `[computer_use]`：`enabled`（默认勾选状态）/ `max_steps`（**默认 50**，设置页可改 1–500）/ `settle_ms`(180) / `annotate`(true)。`ComputerUseLoop::m_maxSteps`、`HudWindow` 默认进度条上限与 `MainWindow::kDefaultCuMaxSteps` 三处一致为 50。

## 8. 重要限制（必须知道）

- **需要视觉模型**：loop 发的是 OpenAI vision 格式（`content: [{type:"text"},{type:"image_url",image_url:{url:"data:image/jpeg;base64,..."}}]`）。
  默认的 `deepseek-chat` **不支持图片输入**。**已实测可用的配置**：SiliconFlow `[llm] baseurl=https://api.siliconflow.cn/v1/chat/completions`、`model=deepseek-ai/DeepSeek-V4.1-Flash`、`apikey=pk-…`（`--cu-live-selftest` 8/8 PASS，模型自己定位按钮并输出 circle/click/label/done）；或者 DeepSeek 官方 `https://api.deepseek.com/v1/chat/completions` + `deepseek-flash`（即 DeepSeek-V4.1-Flash，支持图片，但需账户有余额）；其它 OpenAI 兼容视觉模型（`qwen-vl-max`、`gpt-4o`、`glm-4v` 等）同理。
  历史：DeepSeek 官方 `deepseek-flash` + 旧 key 曾实测 `HTTP 402 Payment Required`（`/user/balance` `is_available=false`，4.2 秒内 `model.failed` → `finish(false, 清晰错误)`，无崩溃/挂起），属余额问题。
- **模型输出不稳定**：真实视觉模型偶尔会输出 DSL 模板占位符（如 `label X Y "文字" [color=white]`）或自行 `press esc / hotkey alt+tab`。已加：prompt 只准操作沙箱窗口+只用 circle/click/label/done、解析纠错重试 1 次（`action.parse_retry`）、批注默认 TTL 60s（跑 `--cu-live-selftest` 时保持桌面空闲，不要切窗口）。
- **UIPI**：本程序以 Medium 完整性运行，向管理员窗口点击/输入会被系统静默丢弃；`WindowsInput` 会在注入前检测并返回明确错误（`Windows UIPI 拦截：…`）。要操作管理员窗口请以管理员身份运行 VoiceChat。
- **坐标是虚拟桌面物理像素**：`ScreenCapture::physicalDesktopRect()`（SM_XVIRTUALSCREEN 等）为原点，多屏拼接时归一化 0..1000 覆盖整个虚拟桌面，单屏时就是主屏。
- **批注不进截图**：`SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE)` 成功时（Windows 10 2004+）批注层不会被 GDI BitBlt 截到；失败时 loop 在截图前临时 `hide()` 批注层再 `show()` 兜底。
- `wait` 尊重模型请求的等待时长（DSL 限制 0..10000ms）：每 200ms 抓帧比较，屏幕变化 ≥1.2% 立即结束（detail 写「等待 X ms（屏幕变化提前结束）」），语音插话/停止立即结束（「语音插话打断」），不再固定切片死等/暂停冻结；每步之间固定 `settle_ms`（默认 **180ms**，与 MiniSkydive 一致）等界面反应。
- 模型帧与落点标记：发给模型的是 `ScreenCapture::scaleToMaxEdge(frame, 1280)`（1920×1080→1280×720，JPEG q65），`modelFrameSize()` 与 `toPhysical()` 共用同一尺寸；`drawPointerMarker()` 在下一步截图绘制白圈+红环+十字+中心点，`model.request` 事件带 `model_w/model_h/pointer_marker`。
- 语音暂停/恢复（2026-12-26 修复）：任务中运行中说「暂停/暂停一下」→ `softPause(true)`；暂停中说「继续/恢复/继续执行/接着」→ 解除软暂停并继续。手动点「暂停」不会被环境噪声/识别失败（空结果）自动解除；新增 9s 采集看门狗（VAD 因噪声一直 active 时强制收尾）+ 8s 识别看门狗（ASR 不回时中止并恢复），避免悬浮窗软暂停卡死。
- **模型请求健壮性**：`OpenAIChatClient` 默认 120 秒无响应即超时中止（`请求超时（120 秒无响应）`）；连接被拒 / 超时 / 连接被重置 / 主机不可达 / 临时网络故障等「瞬时」错误，且本轮还没收到任何正文时，会自动重试 1 次（间隔 900ms，`model.retry` 事件），HTTP 4xx/5xx 与已收到部分正文后的失败不重试。超时/重试只有代码路径，暂无专门自动化用例。
- **批注生命周期**：任务完成或停止后，批注在屏幕上再停留 2 秒（`kOverlayLingerMs`）供用户看清，然后 `clearAll()` 并 `hide()` 批注层；同一时刻启动新任务会作废旧回调（epoch 守卫）并由 `startTask` 先清掉上一场遗留的批注。连续任务（如批量自检）不会串批注。

## 9. 自检

> 第 12 轮最终结果（2026-12-26 16:49–16:50，`evindence/e2e/`）：`--cu-selftest` **54 项 PASS**（新增 `dsl.label.curly_quotes`、`t1.pointer_marker_and_pixel_frame`、`t8.overlay_styles_*`，坐标基准改为 1280×720 截图像素）；`--cu-net-selftest` **6 项 PASS**；`--cu-ui-selftest` **27 项 PASS**；`--cu-live-selftest` **8 项 PASS**（SiliconFlow `deepseek-ai/DeepSeek-V4.1-Flash`，5 步 30640ms，模型请求占 28888ms；`click 368 275`→物理 (552,413)，距目标中心 2px；第 2 步误点后第 3 步借红十字符号自纠命中；`label 368 330 "已点击" color=yellow size=24` 引号正确）。以下旧小字中的「47 项 / 归一化坐标 / 旧 live 4 步」为第 11 轮历史记录。

```bat
:: 离线端到端（mock 模型回复）——54 项检查，产出 evindence/e2e/*
build\VoiceChat.exe --cu-selftest

:: 真实 HTTP(SSE) 端到端：先起本地「mock 视觉模型」，再跑（6 项检查）
Python tools\chatprobe\mock_cu_server.py --port 18081 --log evindence\e2e\mock_cu_requests.jsonl
build\VoiceChat.exe --cu-net-selftest http://127.0.0.1:18081/v1/chat/completions

:: 主窗口 GUI 级端到端（27 项检查 = 主任务 13 + 全局 Esc 3 + 悬浮窗 HUD 11）：真实 MainWindow 实例，走用户打字→发送的同一条路径
Python tools\chatprobe\mock_cu_server.py --port 18081 --log evindence\e2e\mock_cu_ui_requests.jsonl
build\VoiceChat.exe --cu-ui-selftest http://127.0.0.1:18081/v1/chat/completions

:: 真实视觉模型联网（8 项）：已实测 SiliconFlow + deepseek-ai/DeepSeek-V4.1-Flash
$env:VOICECHAT_LLM_APIKEY = "pk-你的key"
build\VoiceChat.exe --cu-live-selftest https://api.siliconflow.cn/v1/chat/completions deepseek-ai/DeepSeek-V4.1-Flash
```

一键重跑并归档证据：`pwsh -File tools\run_cu_evidence.ps1`（会移动真实鼠标/敲真实键盘，约 30~45 秒，保持桌面空闲；环境变量 `VOICECHAT_LLM_APIKEY/VOICECHAT_LIVE_ENDPOINT/VOICECHAT_LIVE_MODEL` 设了才会跑 live，否则跳过）。

三个自检都会：建一个置顶沙箱窗口（大按钮 + 点击计数 + 自测输入框）→ 真实 `SendInput` 点它 → 在批注层画圈/写字 →
用 `ScreenOverlay::compositeOnto()` 把屏幕与批注合成为 `shot_annotated*.png` → 校验会话存储文件 → 写结果 JSON 到 `evindence/e2e/`。

**离线 54 项**覆盖（第 12 轮）：
- DSL 解析 16 项 + `capture.physical_desktop`（1920×1080）+ `overlay.shown excludedFromCapture`；
- 测试 1 点击 + 画圈（沙箱按钮中心物理 (550,414) → 归一化 (287,384)，circle 半径默认 88px，`clicks=1`，label 亮绿「已点击」/say/done，2 帧 / 18 行 events / 7 行 history；JSON 的 `test1` 是当场快照）；
- 测试 2 双工语义（软暂停期间 click 排队 `action.queued`，插话「慢一点，先别点」进上下文，恢复后 flush `resumed:true` → done，clicks 恰好 +1）；
- **测试 3 真实键盘注入**：`click` 聚焦自测输入框（物理 (550,635) → 归一化 (287,589)）→ `type "Hello Skydive 你好，双工语音！"`（`KEYEVENTF_UNICODE`，中文可用）→ `hotkey ctrl+a` → `press backspace` → 输入框清空；
- **测试 4 失败路径**：乱答（`frobnicate 1 2 3` → 第 1 次全不可解析 → `action.parse_retry` 喂回模型重试 1 次 → 仍不可解析才 `action.parse_error` → finish(false,「模型没有给出可执行动作：…」)）；`max_steps=1` 的 `noop` → finish(false,「达到最大步数 1」）；同一秒两场会话落到 `runs/<ts>` 与 `runs/<ts>-2`（自动加后缀）。
- **测试 5 暂停保持 + 批注生命周期**（4 项，`t5.*`）：第 1 步回复前 `softPause(true)` → mock 回 `circle`（纯批注仍立即生效 `inkWhilePaused=1`）→ 等 800ms（settleMs=250）确认仍是 `step=1`、只发生过 1 次 `stepStarted`（暂停中不进入下一步）→ `softPause(false)` → 第 2 步 → `done "暂停后恢复完成"`；结束后 `ink@finish=1 / visible=1`，等 2.6s 后 `ink=0 / hidden=1`；同时确认上一场（测试 4）结束后的延迟清理已生效（`prevClean ink=0 hidden=1`）。
- **测试 6 输入健壮性**（`t6.*`）：`win/super/meta` 在组合键与单独按下都映射到 `VK_LWIN(0x5B)`（此前错映射成 Ctrl）、`ctrl=0x11`；`pressKeys(ctrl+bogus)` 整条报错「无法识别的按键：bogus（组合键 ctrl+bogus）」；真实 `drag` 在沙箱输入框里拖选文字，选中 `elect-sample ⊆ drag-select-sample`（`bringToFront` 改纯 Win32 定位 + `focusEdit()`；首击被抢焦点吞掉时自动重试最多 2 次并把尝试次数写进 detail）。
- **测试 7 暂停中同回复 click+done**（`t7.*`）：暂停中模型一个回复同时给 `click` 与 `done "…"` → 两者都进 `m_pending`（pending=2、clicks 不变、任务未结束）→ 恢复后先 click 再 done，`clicksDelta=1`、summary「暂停中同回复的点击已补执行」。
- **第 12 轮新增**：`dsl.label.options`（bg/size/align）、`dsl.marker.options`、`dsl.underline.alias`、`dsl.label.curly_quotes`（中文弯引号）；`t1.pointer_marker_and_pixel_frame`（第 1 步无红标、点击后下一步有红标，model_frame 1280×720，目标截图坐标 (367,276)）；测试 8 批注样式 `ellipse 400 280 150 44 color=blue width=5` + `marker 250 340 550 340 color=amber width=20` + 长中文 `label 250 330 "..." color=yellow bg=off size=24 align=left` + `underline 250 370 550 370 color=red width=4`，inkCount=4，合成图 `shot_styles.png`。JSON 字段改名 `target_screenshot_pixel` / `edit_center_screenshot_pixel`，新增 `model_frame`。

**真实视觉模型联网（`--cu-live-selftest`，8 项，`live.*`）**：`--cu-live-selftest [endpoint] [model] [apikey]`（key 也可走环境变量 `VOICECHAT_LLM_APIKEY`）。起同一个置顶沙箱窗口（蓝色「目标按钮 · Target」+ clicked 计数），让**真实视觉模型**看整屏截图自己定位按钮，任务文本要求：circle 圈按钮 → click 点一次 → label 写「已点击」→ done（只准操作沙箱窗口，只用 circle/click/label/done）。检查：`live.loop_finished_ok`、`live.button_clicked`（真实 SendInput 点中）、`live.overlay_ink`（结束瞬间批注层仍有批注，inkAtFinish≥1）、`live.multi_step`、`live.frames_saved`、`live.session_store`、`live.annotated_png`（`live_shot_annotated.png` 存在且当时批注可见 inkAtFinish≥1）、`live.overlay_cleaned_after_finish`（结束后 2.4s 批注自动清除+隐藏）。结果写 `evindence/e2e/cu_liveselftest_result.json`、`live_events.jsonl`、`live_history.txt`、`runs-live/<ts>/`。**当前状态**：2026-12-26 16:04 SiliconFlow `deepseek-ai/DeepSeek-V4.1-Flash` 真模型 **8/8 PASS**：4 步、clicks=1、elapsed 11176ms、parse_errors=0，动作 `circle 287 382 210 color=red width=5`（圆心物理 551,412 r=402px）→ `click 287 382 left`（物理 551,412，点中目标 550,414）→ `label 300 465 "已点击" color=yellow`（锚点 576,502）→ `done`；`live_shot_annotated.png` 可见红圈套住蓝色按钮、`已点击`、`clicked = 1`；会话 `runs-live/20261226-160432`。历史：14:48 用 DeepSeek 官方 `deepseek-flash` + 余额 0 的 key 实测 `HTTP 402`，留下真实网络失败路径证据；真实视觉模型输出有波动（偶尔坐标偏/乱按 Esc/输出占位符），且桌面被用户占用时沙箱可能被遮挡，重跑需空闲桌面。
> 注意：默认批注 TTL 已从 8s 提到 **60s**（`ActionDsl.h` `ttlMs=60000`）——真实模型单步曾思考 17s，TTL 太短会让圈/标签在模型还没 `done` 时就消失，`live.overlay_ink`/`live.annotated_png` 会正确判 FAIL；批注的最终清理由 loop 结束后的 2s 延迟清理负责。live 自检若模型自己乱按 `esc/alt+tab` 或输出占位符，可重跑（或看 `parse_retry` 是否兜住）。

`--cu-ui-selftest` 的行为（27 项 PASS）：构造真实 `MainWindow`（逻辑屏 1536×864 @dpr1.25 下窗口 1050×655 摆到 (482,234)，关 TTS），通过测试钩子环境变量
`VOICECHAT_LLM_BASEURL` / `VOICECHAT_LLM_MODEL` / `VOICECHAT_LLM_APIKEY` / `VOICECHAT_CU=1` 注入 mock 视觉模型并预置勾选
「屏幕操作」，再调 `window.submitText("点击屏幕上的目标按钮并在按钮上画圈标注")`，校验 `cuLog` 彩色动作日志（421 字符，纯文本：`任务： / 成功 circle / 成功 click / 成功 label / 播报： / 成功 done / 结束（完成）`）、聊天区总结（`完成：本地 mock 视觉模型：点击并标注完成`）、
`clicks=1`、批注 ink 数 2、**`cuPreview` 实时预览有 pixmap（471×265）**、**进度条 2/50 + 步数标签「已完成 · 共 2 步」**、**`ui.default_max_steps`（`MainWindow::kDefaultCuMaxSteps==50` 且进度条范围 0..当前 maxSteps）**、**暂停按钮复位禁用且文字为「暂停」**、
**`ui_window.png` 离屏抓图（1313×819，界面无 emoji）** 与会话存储（会话 `build/runs/20261226-160240`，由 `tools/run_cu_evidence.ps1` 拷进 `evindence\e2e\runs-ui\`）。
另有 3 场不含在 2 步任务内的验证：**Esc 全局热键 3 项**（`ui.esc_hotkey_idle_unregistered` / `registered_during_task` / `stops_task`，用 `PostThreadMessageW(WM_HOTKEY, stopHotkeyId(), …)` 走真实 `nativeEventFilter`，断言 `stopTask("Esc 全局急停")` 生效且结束后注销；若同一台机器另有 VoiceChat 实例正在跑任务占着 Esc 热键，注册会失败——自检前先退出其它实例）与**悬浮窗 HUD 11 项**（`ui.hud_auto_shown_with_cu`、`hud_mirrors_conversation`（最后一条含「完成：」）、`hud_bubbles_not_clipped`（`bubblesFit()`：所有可见气泡 height ≥ heightForWidth(width)）、`hud_task_timeline`、`hud_preview_thumbnail`、`hud_collapse_toggle`（展开 440→折叠 50→展开 440）、`hud_grab_png`（540×550=432×440@1.25，存 `evindence/e2e/ui_hud.png`）、`hud_handsfree_state`（免提常听呈现：麦克风禁用以「免」、免提键勾选、phase=listening、hint「正在听… 直接说话，说完自动发送（免唤醒）」且不含「点麦克风/小乐」；另存 `ui_hud_handsfree.png`）、`hud_input_submits_task`（悬浮窗输入行 `returnPressed` 提交任务，输入框清空且任务启动）、`hud_pause_button`（点暂停→phase=paused 且按钮文字变「继续」，再点恢复）、`hud_stop_button`（点停止→任务以 summary 含「悬浮窗」中止、结束后按钮复位））。

注意：自检会移动**真实鼠标 / 敲真实键盘**点击屏幕上的沙箱窗口，需保持桌面空闲（否则真实点击可能落到其他窗口上）；测试 2 用相对计数 `clicksBefore2+1` 判定。结果 JSON 的 `test1` 是测试 1 结束时写下的**当场快照**（`clicks=1`、`actions` 4 条），不会再被后续测试污染；`test1_session` 给目录名、`task1_attempts` 记录 UI 主任务第几次尝试成功。
另外 125% 缩放下 1050 宽主窗口与 760 宽沙箱无法并排不重叠，整屏合成图里沙箱会挡住主窗口左上角，完整 UI 以 `ui_window.png` 为准。