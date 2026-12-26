# VoiceChat · Qt 原生语音聊天与 Computer-Use（仓库 qt-cu）

> 仓库名 **qt-cu** = **Qt Computer-Use**：Qt 6 桌面双工语音 + 屏幕操作（computer-use）助手，项目内部名称 VoiceChat。

Qt 6 Widgets（C++）桌面语音聊天工具：**按住说话 → 百度实时语音识别（WebSocket 流式）→ OpenAI 兼容大模型（SSE 流式）→ 本机 TTS 朗读**。

## 功能

- 语音输入：两种操作方式可切换——**长按说话**（按住录、松开结束）或**点击说话**（点一下开始、再点一下结束），实时显示识别中间结果
- 实时识别：百度智能云「实时语音识别」WebSocket 协议（`wss://vop.baidu.com/realtime_asr`），16kHz/16bit/单声道 PCM，160ms 一帧推流
- 大模型：标准 OpenAI 协议 `POST /chat/completions`（`stream: true`），BaseURL / Model / API Key 均可配置，默认指向 DeepSeek
- 朗读：默认**百度语音合成**（音色可选 度小美/度小鹿/度逍遥/度丫丫/度小娇/度小鹿Plus，语速 spd 可上调到比默认更快），合成失败自动回退本机 SAPI；可勾选关闭
- 文本输入：也能直接打字，`Ctrl+Enter` 发送
- 免提闭环：勾选「免提模式」后一直监听，说唤醒词 **「小乐」** 进入对话，说完自动断句识别、自动请求大模型、自动朗读，回完继续听；20 秒无话自动退出对话态
- 配置持久化：`config.ini`（exe 同目录），也可在「设置」对话框里改
- **屏幕操作（computer-use）**：勾选「屏幕操作」后，发出的消息/语音会进入 computer-use loop——**截屏 → 视觉大模型 → 动作 DSL（click / type / scroll / hotkey…）→ Win32 SendInput 注入 → 复核 → 再截屏**；可以在屏幕透明批注层上**画圈/画椭圆/画线/写标签**（点击穿透、不进截图）；免提模式下开口说话会**软暂停并把话当插话**，说完自动恢复；Esc / 「停止屏幕任务」/ 说「停止」随时急停。详见 [docs/computer-use.md](docs/computer-use.md)
- **悬浮窗工作模式（HUD）**：桌面置顶的无边框圆角悬浮窗（`src/HudWindow.*`），**语音对话 + 大模型流式回答 + 屏幕操作控制台**全在里面完成，不用切回主窗口。开启「屏幕操作」= 自动弹出悬浮窗；也可 `build\VoiceChat.exe --hud` 直接以悬浮窗模式启动（主窗口最小化待命）。见下文「悬浮窗工作模式（HUD）」一节

## 朗读（TTS）

- 引擎 `tts/engine=baidu`：走 `https://tsn.baidu.com/text2audio`（`aue=3` 拿 mp3，`QMediaPlayer` 直接播），token 由 `[asr] apikey + secret` 去 `aip.baidubce.com/oauth/2.0/token` 换取并缓存
- 音色 `tts/per`：0 度小美 / 4 度小鹿（默认）/ 1 度逍遥 / 3 度丫丫 / 5 度小娇 / 5118 度小鹿Plus
- 语速 `tts/spd`：0–15，百度默认 5，默认给 **8**（同样一句话 ~8.6s → ~6.6s，快约 23%）
- 失败兜底：token 或合成报错（网络、配额）时自动切 `tts/engine=local` 用本机 SAPI 播，语速也调快到 `rate=0.35`，保证"总还能说话"
- 想听不同音色再定：`samples\` 下有 度小美/度小鹿/度逍遥/度小鹿Plus 与 语速 5 vs 8 的对比 mp3

## 屏幕操作（computer-use）

参考开源项目 **MiniSkydive**（`MiG-NJU/MiniSkydive`）的 Windows 执行器 / 动作 DSL / 透明叠加层语义，纯 C++ / Qt6 实现：

| 模块 | 说明 |
| --- | --- |
| `src/ScreenCapture.*` | Per-Monitor V2 DPI 感知；`GetDC(0)` + `CreateDIBSection`(top-down) + `BitBlt(SRCCOPY｜CAPTUREBLT)` 抓整个虚拟桌面（物理像素）；`modelFrameSize()` 统一模型帧尺寸，长边 ≤1280 / JPEG q65 给模型 |
| `src/WindowsInput.*` | `SendInput` 鼠标绝对坐标（虚拟桌面 0..65535）/ 滚轮 / `KEYEVENTF_UNICODE` 文本（中文可用）/ 热键 / drag 线性插值 / `ShellExecuteW` open_app·open_url；**注入前 UIPI 检测**（目标窗口完整性更高时直接报错，而不是静默失败）；合成事件打 `SKYD` 标记 |
| `src/ScreenOverlay.*` | 覆盖整屏的无边框透明顶窗：`WindowTransparentForInput` + `WS_EX_TRANSPARENT`（点击穿透）、`WS_EX_NOACTIVATE`（不抢焦点）、`WDA_EXCLUDEFROMCAPTURE`（批注不进截图）；circle / ellipse / pen / marker（半透明宽笔高亮）/ label（`bg=on|off`、`size=10..96`、`align`、自动换行夹边）/ caption / clear，带 `color/width/ttl`；`compositeOnto()` 把截屏与批注合成一张图（界面预览与证据图共用） |
| `src/ActionDsl.*` | 一行一条命令的 DSL（坐标 = **发给模型的截图精确像素**，1280×720 下 X 0..1279、Y 0..719，禁止归一化）：`click/double_click/right_click/move/drag/scroll/type/press/hotkey/open_app/open_url/wait/circle/ellipse/pen（别名 line/underline/stroke）/marker/label/caption/clear/say/done/escalate/noop`；支持中文弯引号 `“…”` 文本；`win/super/meta` 都映射到 `VK_LWIN(0x5B)`，组合键里出现未知按键整条报错而不是静默丢弃；批注默认 `ttl=60000` |
| `src/ComputerUseLoop.*` | loop 状态机：SSE 流式**逐行解析边吐边执行**、一次一步、`max_steps`、`settle_ms`（默认 **180ms**）、**像素坐标闭区间映射** `x/(modelW-1)*(physW-1)`、下一帧截图**红十字符号回标上一步落点**、**软暂停 / 插话 / 恢复**（暂停中纯批注与 `say` 立即生效、输入类动作**与 done/escalate 都排队**，恢复后按序补执行再结束；**暂停期间不进入下一步**）、事件驱动 `wait`（每 200ms 抓帧比较，屏幕变化 ≥1.2% 或语音插话/停止立即结束，总时长 0..10000ms）、会话落盘 `runs/<时间戳>/{history.txt, events.jsonl, frames/seq_NNNN.jpg}`（同秒重复启动自动加 `-2/-3` 后缀）；**模型解析纠错重试**、**批注生命周期**（结束后停留 2 秒自动清除）、内置 `OpenAIChatClient` 120s 超时 + 瞬时网络错误自动重试 1 次 |
| `src/MainWindow.*` | 双栏卡片式界面：左「对话」卡片（通栏对话行列表、输入框、说话/发送/免提）；右「屏幕操作 · COMPUTER-USE」工作台（启用开关、**实时预览最近一帧截屏+批注**、步数进度条、**暂停/继续**、停止、彩色动作日志、打开会话目录）；与免提 VAD 联动（开口→软暂停，说完→插话并恢复，停止词→中止）；**全局 Esc 急停**（任务期间 `RegisterHotKey` 注册系统级 Esc 热键，切到别的窗口也生效，任务结束自动注销）；把状态机/对话/loop 事件全量同步给悬浮窗 |
| `src/HudWindow.*` | **桌面悬浮窗（HUD）**：`FramelessWindowHint + WindowStaysOnTopHint + Tool + WA_TranslucentBackground + WA_ShowWithoutActivating`，圆角深色毛玻璃面板，可从顶栏拖动、双击或 `–` 折叠成胶囊（展开变 `+`）；真圆角对话气泡（用户靛蓝右对齐 / AI 浅色左对齐 / 流式光标 `▍`）、屏幕操作任务面板（任务名、步数标签、进度条、**截屏+批注缩略图**、步骤时间线、暂停/继续文字按钮、红色停止）、底部大麦克风按钮（长按/点击跟随主窗口说话方式，录音时变红「停」，免提时显示「免」）、免提开关、主窗口按钮、可选打字输入行；**整套 UI 不使用 emoji**（按钮与状态全部用中文/简单符号：`暂停`/`继续`/`设置`/`–`/`+`/`×`/`成功`/`失败`/`任务完成`）；`WDA_EXCLUDEFROMCAPTURE` 让悬浮窗**不出现在发给视觉模型的截图里**；位置记忆（只有用户真的拖动过才写 `[hud] x/y`） |
| `src/CuSelfTest.*` | `--cu-selftest`（离线 mock 模型，**54 项**检查，含像素帧/落点标记/批注样式 4 项）、`--cu-net-selftest`（真实 HTTP+SSE，6 项检查）、`--cu-ui-selftest`（真实主窗口 GUI 级端到端，**27 项** = 主任务 13 + 全局 Esc 3 + 悬浮窗 HUD 11）与 `--cu-live-selftest`（**真实视觉模型联网**，8 项检查：模型自己按 1280×720 截图像素定位按钮 → circle → click → label → done，key 走 `VOICECHAT_LLM_APIKEY`）；一键重跑 `tools/run_cu_evidence.ps1`；对比结论见 `evindence/开源对比结论.md` |

**注意**：loop 发的是 OpenAI vision 格式（`content:[{type:"text"},{type:"image_url",image_url:{url:"data:image/jpeg;base64,..."}}]`），
需要 `[llm]` 配一个支持图片输入的模型。**本仓库已实测可用**：SiliconFlow `https://api.siliconflow.cn/v1/chat/completions` + `deepseek-ai/DeepSeek-V4.1-Flash`（见下文「换真实视觉模型」分步操作）；其他 provider 的 vision 模型（`qwen-vl-max`、`gpt-4o`、`glm-4v` 等）同样可用。默认的 `deepseek-chat` 是纯文本模型，不支持图片。
`[computer_use]` 配置节：`enabled=false / max_steps=50 / settle_ms=180 / annotate=true`。**单次任务最大步数默认 50**（设置页「屏幕操作最大步数」可改，范围 1–500，写入 `computer_use/max_steps`，立即生效）。模型坐标基准为「发给模型的 1280×720 截图精确像素」，下一帧截图会画红圈+十字回标上一步实际落点。

## 悬浮窗工作模式（HUD）

参考 Skydive 的「悬浮窗即工作台」形态：**启动悬浮窗之后，说话、看回答、看 AI 每一步在屏幕上做什么、暂停/停止，全部在悬浮窗里完成，不用切回聊天窗口**。

- 打开方式：① 主窗口勾选「屏幕操作」（= 进入悬浮窗工作模式，悬浮窗自动弹出）；② 主窗口右上角「悬浮窗」按钮随时显示/收起；③ 启动参数 `build\VoiceChat.exe --hud`（启动即弹悬浮窗，主窗口最小化待命）。
- 悬浮窗内容（自上而下）：
  - 顶栏：Logo + `VoiceChat` + 状态灯（就绪/待唤醒/正在听…/识别中…/思考中…/播报中…/屏幕操作中/已暂停）+ 拖动/双击折叠；右侧「屏幕」开关（= 主窗口「屏幕操作」）、暂停/继续（文字按钮）、设置、折叠 `–/+`、收起 `×`
  - 对话气泡：用户语音/文字（靛蓝，右）与 AI 流式回答（浅色，左，带 `▍` 光标；出错/中止用警示色气泡），真圆角、可滚动；长文本自动换行不裁切
  - 屏幕操作任务卡（有任务时出现）：任务名、`第 N / M 步` 标签、进度条、**最近一帧「截屏+批注」缩略图**、步骤时间线（`成功 circle… / 失败 … / 任务完成…`）、红色「停止」按钮
  - 输入行：可直接打字，回车发送（任务进行中 = 插话，与语音插话走同一路径）
  - 底部：大麦克风按钮（长按/点击跟随主窗口「说话方式」，录音时变红「停」，免提时常听显示「免」）、当前状态提示、`免提` 开关、`主窗口` 按钮
- 语音链路与主窗口完全共用：**打开悬浮窗（勾选「屏幕操作」/ 点「悬浮窗」/ `--hud`）会自动进入免提常听，且悬浮窗语音模式不需要唤醒词**——麦克风持续输入，不用再点麦克风或长按，直接说话即可（HUD 提示「正在听… 直接说话，说完自动发送（免唤醒）」，空闲也不会 20 秒退出）；任务中开口会自动软暂停并作为插话：运行中说「暂停/暂停一下」→ 软暂停，暂停中说「继续/恢复/继续执行/接着」→ 恢复执行（ASR partial 一出现命令词就立即执行，不等 VAD 说完/final；暂停中说「暂停」保持暂停、不会被 final 误恢复；手动点「暂停」不会被噪声识别空结果自动解除），说「停止/别动/取消…」中止任务，播报时开口直接打断；语音看门狗在 VAD 长时间不判静音或 ASR 不返回时强制收尾/恢复，避免暂停卡死；`wait` 最长 10000ms，每 200ms 抓帧比较、屏幕变化 ≥1.2% 提前结束，语音插话/停止立即结束等待。主窗口里单独勾选「免提模式」时仍保留「小乐」唤醒，避免在聊天窗口里误触发。收起悬浮窗（`×` 或「隐藏悬浮窗」）会同时关掉常听麦克风。若还没填百度语音凭据，悬浮窗照常打开，设置里填好并点确定后自动进入免提（状态栏有提示；也可先打字或点麦克风按钮）。Esc 仍是全局急停。
- 悬浮窗不抢焦点（`WA_ShowWithoutActivating`），并从屏幕捕获中排除（`WDA_EXCLUDEFROMCAPTURE`）——**不会出现在发给视觉模型的截图里**，不会干扰模型判断；拖动过位置会记在 `config.ini` 的 `[hud] x/y`（没拖过不写）。
- 自检：`--cu-ui-selftest` 里 11 项 HUD 检查（自动随「屏幕操作」出现、置顶/无边框/半透明/不抢焦点、气泡镜像对话、气泡不被裁切 `bubblesFit()`、任务时间线、缩略图、折叠/展开、`ui_hud.png` 离屏抓图、免提常听呈现 `ui.hud_handsfree_state`（麦克风显示「免」且禁用、免提键勾选、提示含「正在听」「免唤醒」且不含「点麦克风/小乐」；另抓 `ui_hud_handsfree.png`）、悬浮窗输入行回车提交任务、暂停/继续按钮循环、停止按钮中止并复位）。

### 换真实视觉模型（以 SiliconFlow 为例，已实测）

1. 在主窗口「设置」里：**大模型 接口地址** 填 `https://api.siliconflow.cn/v1/chat/completions`，**模型名** 填 `deepseek-ai/DeepSeek-V4.1-Flash`，**API Key** 填 SiliconFlow 的 key（`pk-…`）→ 保存。也可以在下拉「视觉模型快捷填充」里直接选 `SiliconFlow · deepseek-ai/DeepSeek-V4.1-Flash`（另有 DeepSeek 官方 `deepseek-flash`、通义 `qwen-vl-max` 预设）；填好 Key 后点 **「测试视觉能力」**，程序会发一张 64×64 双色小图，本地立即显示「通过：模型能看图，回复：…」或「未通过：不支持图片或调用失败：…」。同一页还有 **「屏幕操作最大步数」**（默认 50，1–500）。
2. 或直接改 `build\config.ini` 的 `[llm]`：`baseurl=https://api.siliconflow.cn/v1/chat/completions`、`model=deepseek-ai/DeepSeek-V4.1-Flash`、`apikey=你的key`。
3. 验证模型能看图：`pwsh -File tools\run_cu_evidence.ps1`（脚本会从环境变量 `VOICECHAT_LLM_APIKEY / VOICECHAT_LIVE_ENDPOINT / VOICECHAT_LIVE_MODEL` 取 live 自检配置；不设则跳过 live 项）。或单独跑：
   ```powershell
   $env:VOICECHAT_LLM_APIKEY = "你的key"
   build\VoiceChat.exe --cu-live-selftest https://api.siliconflow.cn/v1/chat/completions deepseek-ai/DeepSeek-V4.1-Flash
   ```
   8 项全 PASS → 模型确实能看图并自己算出按钮坐标（见 `evindence\e2e\cu_liveselftest_result.json`）。
4. 回到悬浮窗/主窗口：勾选「屏幕操作」说一句话即可。DeepSeek 官方 `deepseek-flash` 同样支持图片，但要有余额（余额 0 会直接 `HTTP 402`，`deepseek-chat` 不支持图片）。

## 打包分发（给别人用）

```bat
VoiceChat\scripts\pack.bat
```

产物：`dist\VoiceChat-1.0-win64.zip`（约 21 MB，解压后 ~47 MB），里面是自包含目录 `VoiceChat\`：

- `VoiceChat.exe` + Qt6 DLL + 插件目录（platforms / multimedia / tls / texttospeech / imageformats…）+ avcodec 等 ffmpeg 依赖
- `vcruntime140.dll` / `vcruntime140_1.dll` / `msvcp140*.dll` / `concrt140.dll`（对方没装 VC++ 运行库也能跑）
- `config.ini`（凭据留空，只会提示「缺少凭据」）+ `config.ini.example` + `使用说明.txt`
- 有意剔除了 `dxcompiler.dll`（26 MB，只有视频硬解/QRhi 需要，音频与界面用不到），已实测不影响启动与朗读

对方只需要：解压 → 双击 → 「设置」里填 百度 AppID/API Key/Secret Key + 大模型 Key → 直接说话。

## 免提唤醒（语音闭环）

```
常听 + 750ms 预录缓冲
   └─ 能量 VAD 判定「开口」→ 起 ASR 并补喂预录音频
        └─ 连续静音 700ms 判定「说完了」→ FINISH
             └─ FIN_TEXT → 唤醒词匹配（小乐/乐乐/乐心/了心/小月/小岳）
                  ├─ 未命中 → 留在待唤醒，丢弃这轮
                  └─ 命中 → 取唤醒词之后的文本当问题 → 大模型流式回答 → TTS 朗读
                       └─ 朗读完 → 回到「我在听…」，20 秒无话退出对话态
```

- 状态机：`模式{PushToTalk, Handsfree} × 阶段{Idle, Capturing, Recognizing, Thinking, Speaking}`，状态栏实时显示中文状态
- VAD 参数（`VoiceActivityDetector`）：噪声底自适应 EMA，门限 `max(噪声底×3, 0.006)×scale`，开口需 ≥180ms 语音，静音 ≥700ms 算说完；**朗读期间门限放大 2.5 倍**防扬声器自激
- 打断（barge-in）：朗读过程中检测到人声立刻停止 TTS 并开始新一轮录音
- 唤醒词实测：说「乐心」会被百度识别成「恶心」或直接丢失，所以默认用「小乐」（"你好小乐" → "你好，小乐" 稳定命中）；换板端本地 KWS（如 sherpa-onnx）时只需替换 `stripWakeWord()` 这一段

## 目录

```
VoiceChat
├─ CMakeLists.txt
├─ config.ini            # 实际配置（含凭据，勿外传）
├─ config.ini.example    # 配置模板（含 [computer_use] 节）
├─ docs
│  ├─ 使用说明.txt
│  └─ computer-use.md    # computer-use 设计：DSL / loop / 批注层 / 会话存储 / 双工联动
├─ evindence             # 组件清单与端到端验证证据（见 evindence/README.md）
├─ src
│  ├─ main.cpp           # 入口 + --selftest / --tts-test / --cu-selftest / --cu-net-selftest / --cu-ui-selftest / --cu-live-selftest
│  ├─ MainWindow.h/.cpp  # 界面与业务编排（含 computer-use 开关/日志/双工联动）
│  ├─ AudioRecorder.h/.cpp   # 麦克风采集，统一转 16k/16bit/单声道
│  ├─ BaiduAsrClient.h/.cpp  # 百度实时识别（QWebSocket）
│  ├─ OpenAIChatClient.h/.cpp # OpenAI 兼容流式对话（QNetworkAccessManager）
│  ├─ ScreenCapture.h/.cpp   # computer-use：GDI 截屏（物理像素）
│  ├─ WindowsInput.h/.cpp    # computer-use：SendInput 注入 + UIPI 检测
│  ├─ ScreenOverlay.h/.cpp   # computer-use：透明点击穿透批注层
│  ├─ ActionDsl.h/.cpp       # computer-use：动作 DSL 解析 + 给模型的提示
│  ├─ ComputerUseLoop.h/.cpp # computer-use：loop 状态机 + 会话存储
│  └─ CuSelfTest.h/.cpp      # computer-use：离线/联网端到端自检
├─ tools
│  ├─ asrprobe/          # WAV 回放 → 百度识别 的协议验证工具
│  ├─ chatprobe/         # OpenAI SSE 客户端验证工具 + mock_sse_server.py + mock_cu_server.py（mock 视觉模型）
│  └─ run_cu_evidence.ps1 # 一键重跑 computer-use 三类自检并归档 evindence/e2e（设了 VOICECHAT_LLM_APIKEY 时附带跑真实模型 live 自检）
├─ scripts
│  ├─ env.bat            # 环境变量（Qt / MSVC）
│  └─ build.bat          # 配置 + 编译 + windeployqt
└─ build\VoiceChat.exe   # 产物（已部署 Qt DLL）
```

## 工具链

| 组件 | 位置 |
| --- | --- |
| Qt 6.8.3 (msvc2022_64) | `C:\Qt\sdk\Qt\6.8.3\msvc2022_64`（含 Multimedia / TextToSpeech / WebSockets） |
| CMake 4.x + Ninja | `C:\Qt\sdk\venv\Scripts` |
| MSVC 2022 Build Tools | `C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools` |
| aqtinstall | `C:\Qt\sdk\venv` |

## 构建

```bat
VoiceChat\scripts\build.bat
```

脚本会注入 `vcvars64`、用 Ninja 编 Release，最后跑 `windeployqt` 把 DLL/插件补到 `build\`。

## 运行与配置

1. 打开「设置」，或在 exe 同目录编辑 `config.ini`：

```ini
[asr]
appid=            ; 百度智能云 → 语音技术 → 应用列表 → 应用详情「展开」可见 AppID
apikey=
secret=           ; 语音合成取 token 用（识别本身不需要）
devpid=15372      ; 15372 普通话(带标点) / 1537 纯中文 / 19362 远场

[llm]
baseurl=https://api.deepseek.com/v1/chat/completions   ; 任意 OpenAI 兼容完整 URL
model=deepseek-chat
apikey=           ; DeepSeek 或其它兼容服务的 Key
system=你是一个中文语音助手，回答简洁口语化，适合朗读，不要使用 Markdown 格式。

[tts]
engine=baidu      ; baidu 音色好可调速 / local 本机 SAPI
per=4             ; 0 度小美 / 4 度小鹿 / 1 度逍遥 / 3 度丫丫 / 5 度小娇 / 5118 度小鹿Plus
spd=8             ; 0-15，越大越快，百度默认 5

[voice]
style=longpress   ; longpress 长按说话 / tap 点击说话
```

2. 启动 `build\VoiceChat.exe`，左侧下拉选「长按说话」或「点击说话」；缺 Key 时状态栏会提示。

## 自检

```bat
:: 麦克风 + 百度实时识别（对着麦克风说话，默认 4 秒）
build\VoiceChat.exe --selftest 5

:: 只验证"不发声时连接能不能撑住"（不开麦克风，纯静音推流）
build\VoiceChat.exe --selftest-silent 8

:: 只验证朗读：用 config 里的音色/语速合成一句话并播放，播完自动退出
build\VoiceChat.exe --tts-test "你好，我是小乐，现在说话会快一些。"

:: 免提全链路免麦克风复现：用 WAV 按 160ms 节奏代替麦克风，自动开免提
set VOICECHAT_SIM_WAV=C:\Qt\sdk\wk2.wav
set VOICECHAT_DEBUG=1
build\VoiceChat.exe

:: 只验证识别协议：把 16k/16bit/单声道 WAV 按实时节奏推流
tools\asrprobe\build\AsrProbe.exe C:\Qt\sdk\test-speech.wav <appid> <apikey>

:: 只验证 OpenAI SSE 流式解析（先起本地 mock）
python tools\chatprobe\mock_sse_server.py
tools\chatprobe\build\ChatProbe.exe http://127.0.0.1:18080/v1/chat/completions sk-test 你好

:: computer-use 离线端到端自检（mock 模型回复；真实截屏/SendInput 鼠标+键盘/批注层/会话存储，54 项检查）
:: 覆盖：DSL 解析 19 项（含 label/marker/underline 选项与中文弯引号）+ 截屏/批注层 + 测试1 点击+画圈（像素坐标/落点标记）+ 测试2 软暂停/插话/恢复 + 测试3 真实键盘
::      + 测试4 失败路径 + 测试5 暂停保持/恢复/批注自动清除 + 测试6 输入健壮性 + 测试7 暂停中 click+done 排队 + 测试8 批注样式（ellipse/marker/label/underline）
build\VoiceChat.exe --cu-selftest
:: 结果与证据写到 evindence\e2e\（cu_selftest_result.json、shot_before.jpg、shot_annotated*.png、test*_events.jsonl、runs\…）

:: computer-use 真实 HTTP(SSE) 端到端自检：用本地 mock「视觉模型」当大模型（6 项检查）
python tools\chatprobe\mock_cu_server.py --port 18081 --log evindence\e2e\mock_cu_requests.jsonl
build\VoiceChat.exe --cu-net-selftest http://127.0.0.1:18081/v1/chat/completions

:: computer-use 主窗口 GUI 级端到端自检：真实 MainWindow + 勾选「屏幕操作」+ submitText（27 项 = 主任务 13 + 全局 Esc 3 + 悬浮窗 HUD 11）
:: 额外校验工作台：实时预览 cuPreview 有画面、进度条/步数标签复位、默认最大步数 50、暂停按钮复位、ui_window.png / ui_hud.png / ui_hud_handsfree.png 离屏抓图、
:: 全局 Esc 热键注册/触发/注销、悬浮窗（自动随屏幕操作出现、气泡不裁切、任务时间线、免提呈现、暂停/继续/停止按钮、输入行提交任务）
python tools\chatprobe\mock_cu_server.py --port 18081 --log evindence\e2e\mock_cu_ui_requests.jsonl
build\VoiceChat.exe --cu-ui-selftest http://127.0.0.1:18081/v1/chat/completions

:: 或者一条命令跑完上面三类并归档证据（自检会移动真实鼠标，请保持桌面空闲）
pwsh -File tools\run_cu_evidence.ps1

:: computer-use 真实视觉模型联网端到端（不 mock，8 项检查）：模型自己看整屏截图定位沙箱蓝色按钮 → circle → click → label → done
:: key 用环境变量传（不要写进命令行）。已实测：SiliconFlow + deepseek-ai/DeepSeek-V4.1-Flash；DeepSeek 官方 deepseek-flash 需有余额
$env:VOICECHAT_LLM_APIKEY = "你的key"
build\VoiceChat.exe --cu-live-selftest https://api.siliconflow.cn/v1/chat/completions deepseek-ai/DeepSeek-V4.1-Flash
```

## 已验证结论（2026-12-25）

- Qt `QWebSocket` 直连百度实时识别可用；`.NET ClientWebSocket` 发同样帧会被服务端立刻断开（所以没用 .NET 方案）
- `START` 后约 5 秒内没有音频会返回 `err_no -3101 wait audio over time`；静音推流会返回 `-3005 asr server not find effective speech`
- 百度返回的 `MID_TEXT` / `FIN_TEXT` 里 `result`、`err_no` 在 JSON 顶层（不是嵌在 `data` 里）
- 本机麦克风为 Realtek 麦克风阵列，首选格式 48kHz/2ch/Float；程序内部自动降采样成 16k 单声道后推流
- 识别链路实测产出：`你好，这是一次百度实时语音识别的测试。`；GUI 流式对话实测（本地 mock）分块渲染正常
- 免提闭环（模拟音频 `wk2.wav` = "你好小乐，帮我用一句话介绍你自己"，本地 mock 大模型）实测通过：
  `待唤醒：说「小乐」` → `正在听…` → 中间结果 → `识别中…` → `FIN_TEXT 你好，小乐，帮我用一句话介绍你自己。` → `大模型思考中…` → `就绪`（朗读）→ `我在听…（20 秒没说话就退出对话）` → `对话结束，待唤醒：说「小乐」`
- 已知竞态已修：连续对话时上一轮 socket 关闭重开会清空待送音频，导致下一轮开头（含唤醒词）丢失；用 `m_keepPending` 保证重开时保留缓冲
- 双模式实测（2026-12-25 晚，模拟音频 + 真实 DeepSeek）：
  - 点击模式：点「点击说话」→ 录 → 再点一下 → `识别中…` → `大模型思考中…` → 真实 DeepSeek 回答 → 百度合成朗读 → `就绪`
  - 长按模式：快速点一下会走 `按住时间太短，说完整句再松开` 分支（说明 pressed/released 都按新模式正确分发），按钮文案随模式在「按住说话 / 松开结束」「点击说话 / 点击结束」之间切换
  - 朗读实测：`[tts] token ok` → `[tts] mp3 per=4 spd=8` → `Duration 00:00:04.54` → `[tts] finished`，无回退

## 已验证结论（2026-12-26 · computer-use + 悬浮窗）

### 第 12 轮最新结果（最终二进制，16:49–16:50，`evindence/e2e/`）

- **四类自检 54 / 6 / 27 / 8 全 PASS**；详细对比结论见 `evindence/开源对比结论.md`。
- 图标定位：工程把坐标从 0..1000 归一化改为「模型实际收到的 1280×720 截图精确像素」（`x/(modelW-1)*(physW-1)` 闭区间映射），并在下一帧截图绘制红色圆环+十字标出上一步落点（`model.request.pointer_marker` 第 1 步 false、点击后 true）；提示词强调目标视觉中心、禁止归一化/百分比、用红十字符号纠偏。离线 `t1.pointer_marker_and_pixel_frame` PASS（目标物理 (550,414) → 截图 (367,276) → 点击物理 (551,414)）；live 中模型 `click 368 275` → 物理 (552,413)，距目标中心 2px；第 2 步误点后第 3 步看红十字符号自行纠正命中。
- 批注/划线：`label` 支持 `bg=on|off`、`size=10..96`、`align=left|center|right`、按屏宽 46% 自动换行、上下/左右避让夹边；`marker` 改为半透明（alpha 118）宽笔高亮；`line/underline/stroke` 作为 `pen` 别名；解析器支持中文弯引号 `“…”`；离线测试 8 `ellipse+marker+长中文 label(bg=off size=24 align=left)+underline` inkCount=4，见 `evindence/e2e/shot_styles.png`。
- 速度：settle 400→180ms；`wait` 改为事件驱动（每 200ms 抓帧比较，变化 ≥1.2% 或语音插话/停止立即结束，总时长仍 0..10000ms）。live 5 步 30640ms，其中模型请求 [3330, 5042, 14832, 2373, 3311]ms 合计 28888ms（94.3%）；工程固定开销约 1.75s。瓶颈是云端视觉模型推理/网络，不是本工程坐标或绘制。
- 语音暂停/恢复：ASR **partial** 阶段即匹配暂停/继续前缀并立即执行（不再等 VAD 说完或 final）；暂停中说「暂停/停一下」保持暂停不被 final 误恢复；手动暂停不被噪声/空结果解除；Recognizing 时再次开口先中止旧识别并重录；`wait` 中语音插话立即结束等待并记录「等待 X ms（语音插话打断）」。离线 54 项与 UI 27 项覆盖 loop/HUD 侧，真麦克风链路仍需人工确认。
- 限制：未引入 OCR/UIA/局部放大，小图标定位精度上限仍取决于视觉模型；批注未实现箭头/富文本/旋转文字；真麦克风→百度 ASR 语音恢复未自动化。

### 第 11 轮历史记录（14:58–16:04，旧口径：47 / 6 / 27 / 8，坐标 0..1000 归一化、settle 400）
- `--cu-selftest` **47/47 PASS**（`evindence/e2e/cu_selftest_result.json`）：
  - DSL 解析 16 项；`capture.physical_desktop` 1920×1080；`overlay.shown excludedFromCapture=yes`。
  - 测试 1（点击 + 画圈）：沙箱按钮中心物理 (550,414) → 归一化 (287,384)；`circle`（圆心 551,414 r=88 红，ttl=60000）→ `SendInput` 真实点击 → 按钮 `clicks=1` → `label "已点击" color=green`（调色板实测为亮绿）→ `done`；会话 `runs/20261226-160215`：2 帧、events 18 行、history 7 行；`test1` JSON 是**当场快照**（clicks=1、steps=2），不再被后续测试污染。
  - 测试 2（双工语义）：`softPause(true)+injectUserMessage` → 点击排队不执行；恢复后按序补执行 → `done`，clicks 1→2（`runs/20261226-160216`）。
  - 测试 3（真实键盘注入）：`click` 聚焦输入框 (550,635) → `type "Hello Skydive 你好，双工语音！"` → 文本相等 → `hotkey ctrl+a` 全选 → `press backspace` 清空（`runs/20261226-160217`）。
  - 测试 4（失败路径 + 解析纠错重试）：模型只回 `frobnicate 1 2 3` → 第 1 次解析失败 → 把错误喂回模型重试 1 次（`action.parse_retry`）→ 仍不可解析才 `ok:false`「模型没有给出可执行动作：frobnicate 1 2 3」；`max_steps=1` + `noop` → 「达到最大步数 1」；同秒两场自动 `-2` 后缀（`runs/20261226-160219`、`…-160220`）。
  - 测试 5（暂停保持 + 批注生命周期）：暂停中 `circle` 立即生效（ink=1）但等 800ms 仍停在第 1 步；恢复→第 2 步 done；结束后批注停留（ink@finish=1 visible=1），2.6s 后自动清除并隐藏（`runs/20261226-160222`）。
  - 测试 6（输入健壮性）：`win`→`VK_LWIN`(91) 组合与单独均正确、`ctrl`=17、`ctrl+bogus` 报错「无法识别的按键：bogus（组合键 ctrl+bogus）」；真实 `drag` 在沙箱输入框里选中 `elect-sample ⊆ drag-select-sample`（第 1 次尝试成功；`runs/20261226-160227`）。
  - 测试 7（暂停中同一回复 click+done）：pending=2、clicks_while_paused=0、未结束；恢复后先 click 再 done，clicksDelta=1（`runs/20261226-160228`）。
- `--cu-net-selftest` **6/6 PASS**：本地 mock 视觉模型（`tools/chatprobe/mock_cu_server.py`）走真实 `POST /v1/chat/completions` + SSE；2 次请求均带 `image_url: data:image/jpeg;base64,...`，第一行命令被切成两个 SSE chunk 验证半行缓冲；会话 `runs-net/20261226-160233`。
- `--cu-ui-selftest` **27/27 PASS**（真实 `MainWindow` + 真实 HTTP；`evindence/e2e/cu_uiselftest_result.json`）：
  - 窗口 1050×655 摆 (482,234)，HUD 几何 `966,130 432x440`；`VOICECHAT_CU=1` → 「屏幕操作」勾选且**悬浮窗自动出现**（置顶/无边框/半透明/不抢焦点全为真，stdout 与 JSON 一致）；
  - 用户路径：`submitText("点击屏幕上的目标按钮并在按钮上画圈标注")` → 2 步完成（`task1_attempts=1`）；`clicks=1`、`inkCount=2`、动作日志 421 字符（含 `任务： / 成功 circle / 成功 click / 成功 label / 播报： / 成功 done / 结束（完成）`）、聊天区含 `完成：本地 mock 视觉模型：点击并标注完成`、会话 18 行 events + 2 帧 frames（`build/runs/20261226-160240` → 归档 `runs-ui/`）；`cuPreview` 471×265、进度 2/50、「已完成 · 共 2 步」、暂停按钮复位；**`ui.default_max_steps`** 断言默认最大步数=50 且进度条范围 0..50；`ui_window.png` 1313×819、`ui_shot_annotated.png` 整屏合成图；界面无 emoji。
  - **全局 Esc 热键 3 项**：空闲时未注册、`cuHint` 含「全局」；`taskStarted` 瞬间 `isRegistered()=1`；向本线程投递系统同款 `WM_HOTKEY(0x5643)` → `nativeEventFilter → stopTask("Esc 全局急停")` → `ok=0` 且结束后自动注销。
  - **悬浮窗 HUD 11 项**：随「屏幕操作」自动出现；气泡镜像对话（3 条气泡，最后一条含「完成：」）；`ui.hud_bubbles_not_clipped` 断言所有可见气泡 `height >= heightForWidth(width)`；任务时间线 5 行（`成功 circle 287 384 46 … / 成功 click … / 成功 label … / 成功 done … / 任务完成…`）；缩略图 140×79；折叠 440→50→440；`ui_hud.png` 540×550（逻辑 432×440 @dpr1.25）；`ui.hud_handsfree_state` 断言免提常听呈现（麦克风显示「免」且禁用、免提键勾选、phase=listening、提示「正在听… 直接说话，说完自动发送（免唤醒）」且不含「点麦克风/小乐」；同时生成 `ui_hud_handsfree.png`）；**悬浮窗输入行回车提交任务**（输入框清空、任务启动）；**暂停/继续按钮**（暂停中按钮文字变「继续」且 phase=paused，再点恢复）；**停止按钮**（任务中可用 → 点击中止，summary=「悬浮窗「停止」按钮」，结束后复位）。
- `--cu-live-selftest` **8/8 PASS（真实视觉模型 SiliconFlow `deepseek-ai/DeepSeek-V4.1-Flash`，不是 mock）**：elapsed 11176ms、steps 4、clicks 1（真实 SendInput，模型自己定位的按钮中心）、frames 4、events 23、parse_errors 0；
  模型自己给出的动作：`circle 287 382 210 color=red width=5`（圆心物理 551,412 r=402px；目标真值 287,384 → 550,414）→ `click 287 382 left`（551,412，点中）→ `label 300 465 "已点击" color=yellow`（锚点 576,502）→ `done "已在自测窗口的蓝色「目标按钮 · Target」上画圈标注、真实点击一次（clicked = 1），并标注「已点击」。"`；
  会话 `runs-live/20261226-160432`；`live_shot_annotated.png` 实拍：红圈套住蓝色按钮、`已点击` 可读、`clicked = 1` 可见；结束后批注 2s 自动清理。
  多轮实测记录：真实视觉模型输出存在波动（偶尔坐标偏移/乱按 Esc/输出占位符，且用户占用桌面/切前台时沙箱可能被遮挡导致点击未命中），已用 prompt 约束 + 解析纠错重试 + 默认批注 TTL 60s 缓解；重跑时请保持桌面空闲。
- 历史排障注记：DeepSeek 官方 `deepseek-flash` 用旧 key 实测账户余额 0 → `HTTP 402 Payment Required`（`/user/balance` `is_available=false`），属余额问题不是代码问题；成功路径已由 SiliconFlow 真模型覆盖。
- 限制（未覆盖 / 未验证）：本机进程完整性 Medium，未验证向管理员窗口注入（会被 UIPI 拦截并报错）；多显示器未测；**真麦克风 → 百度 ASR → 免唤醒/打断未做自动化用例**（需要真实凭据+麦克风且自检钩子 `VOICECHAT_CU=1` 会跳过自动开麦；loop 侧插话语义由离线测试 7 等价覆盖，HUD 免提呈现由 `ui.hud_handsfree_state` 覆盖）；设置弹窗是模态 `QDialog::exec()`，设置页的快捷填充/测试视觉能力/最大步数控件未做自动化点击（默认 50 有 `ui.default_max_steps` 断言）；`scroll / open_app / open_url` 只有 DSL 解析覆盖；HTTP 超时/重试只有代码路径；悬浮窗真实鼠标拖动/双击折叠未自动化（只有逻辑与离屏渲染）。
- 证据目录：`evindence/`（清单与功能表见 `evindence/README.md`）；一键重跑 `pwsh -File tools\run_cu_evidence.ps1`（环境变量 `VOICECHAT_LLM_APIKEY/VOICECHAT_LIVE_ENDPOINT/VOICECHAT_LIVE_MODEL` 设了才会跑 live）。

## 维护者上手（入口 → 改哪里 → 怎么验）

- 入口：`src/main.cpp` 解析 `--hud`（悬浮窗模式）、`--cu-selftest / --cu-net-selftest / --cu-ui-selftest / --cu-live-selftest` 自检分支，其余正常启动 `MainWindow`。
- 代码地图（自上而下）：
  - `src/MainWindow.*`：主窗口 UI 与全部协调逻辑。语音状态机 `Phase{Idle,Capturing,Recognizing,Thinking,Speaking}` + 免提 VAD；`setStatus()/setPhase()` 是统一出口，都会调用 `syncHud()` 把状态折算成悬浮窗 phase 并推送；`renderChat()` 末尾调用 `syncHudConversation()` 推送对话气泡；`buildUi()` 里 `m_cuCheck::toggled` 是「屏幕操作 = 悬浮窗工作模式」的开关点；`GlobalEscHotkey`（同文件顶部）负责系统级 Esc 注册/注销；loop 的所有信号在构造函数里已接到日志/进度/预览/悬浮窗。
  - `src/HudWindow.*`：独立置顶窗口（无父对象，MainWindow 析构时 `delete m_hud`）。`setPhase/setConversation/setTaskState/pushAction/pushResult/setPreview/setHandsfree/setTalkStyle/setMicActive` 是它的同步 API；`talkPressed/talkReleased/talkClicked/stopRequested/pauseToggled/computerUseToggled/handsfreeToggled/textSubmitted/settingsRequested/openMainRequested/closeRequested` 是它发给 MainWindow 的信号。样式全部在 `buildUi()` 顶部的 QSS 里。
  - `src/ComputerUseLoop.*`：loop 状态机。`startTask/stopTask/softPause/injectUserMessage`、`nextStep/onLlmFinished/processLine/executeLine`；解析纠错重试用 `m_parseRetryLimit/m_parseRetries/m_stepParseErrors`；改判定逻辑先看 `writeEvent()` 产生的事件名（`action.parsed/queued/result`、`pause/resume`、`action.parse_retry`、`session.end` 等），自检就是按这些事件断言的。
  - `src/ActionDsl.*`：DSL 解析（`parseLine`）与给模型的 DSL 文档（`dslDoc()`）。**改 DSL 要同步三处**：`dslDoc()` 文案、`parseLine` 解析、`ComputerUseLoop::executeLine` 执行，并在 `CuSelfTest.cpp` 测试 0 的 DSL 解析用例里加一条。默认 `ttlMs` 在 `ActionDsl.h`。
  - `src/WindowsInput.*`：所有真实键鼠注入（SendInput/UIPI 检测/drag/pressKeys/keyCodeForToken），`src/ScreenCapture.*`：DPI + BitBlt 截屏 + `toJpegForModel()`，`src/ScreenOverlay.*`：点击穿透批注层 + `compositeOnto()`。
  - `src/CuSelfTest.cpp`：所有自检都在这里。`SandboxWindow`（测试 1/3/6/7 的目标窗，带 `buttonCenterPhysical/editRectPhysical/bringToFront/focusEdit`）→ `runComputerUseSelfTest`（离线 54 项）→ `runComputerUseNetSelfTest` → `runComputerUseUiSelfTest`（27 项，含 Esc / HUD）→ `runComputerUseLiveSelfTest`（8 项）。新加检查就在对应函数 `addCheck("tN.xxx", cond, detail)`，并把统计写进 `QJsonObject res`。
- 怎么验：改完先构建（见「构建」），再 `pwsh -NoProfile -File tools\run_cu_evidence.ps1`；**自检会移动真实鼠标/敲键盘，跑的时候别动电脑**（会偶发被抢焦点：离线/UI 的真实点击用例已内置一次重试并如实记录，live 失败先看 `evindence/e2e/cu_liveselftest_result.json` 的 `actions` 与 `runs-live/<ts>/history.txt`）。
- 打包：`scripts\pack.bat`（构建 → `dist\VoiceChat\` → `dist\VoiceChat-1.0-win64.zip`）。`evindence/e2e/` 只保留最近一次 `run_cu_evidence.ps1` 的结果（脚本开头清空重建）；`build/` 里除 exe/DLL/config/`runs/` 外的日志与旧文件可以删。
## 踩坑记录

- 百度云 token 与实时识别是两套东西：`/oauth/2.0/token` 拿的 token 对 `realtime_asr` 不是必需，鉴权靠 START 帧里的 `appid` + `appkey`
- `QAudioSource` 在 Windows 上多半不支持 16k 单声道直采，必须自己转换采样格式（Float/Int32 → Int16）并重采样
- 清华 Qt 镜像缺 6.8.3 XML 元数据，aqtinstall 需走 `download.qt.io` + 代理（`http://127.0.0.1:7890`）
- `.bat` 必须 CRLF 且避免中文，否则 cmd 解析乱
- `START` 之后如果 5 秒内没有二进制音频帧，百度会断链并回 `-3101 wait audio over time`：客户端已改为**不足 5120 字节就补静音凑满一帧**，并在 `FINISH` 后加 6 秒兜底定时器（纯静音时百度可能一条消息都不回）
- 从 PowerShell 启动 GUI 版 exe 想拿日志，必须 `Start-Process -RedirectStandardError`，否则看不到 stderr
- 同一 exe 允许开多个实例，窗口标题完全一样：调试时用 `Get-Process VoiceChat` 看 pid 区分，别对着旧实例截图
- computer-use 踩坑：
  - 新 SDK 的 `winuser.h` 里 `WDA_EXCLUDEFROMCAPTURE` 是宏（0x11），局部常量再叫这个名字会变成 `const DWORD 0x11 = …` 语法错误，改叫 `kExcludeFromCapture`
  - `windows.h` 之前不 `#include <QRect>` 会报 `C2079 “v”使用未定义的 class“QRect”`（Qt 的前置声明不够用）
  - 流式动作解析一定要区分「delta 已经喂过的文本」和 `finished(full)`：否则 mock/非流式路径会把同一段文本解析两遍，**同一条 click 被执行两次**（自测第一次就是 clicks=2 抓出来的）
  - 批注层被 `WDA_EXCLUDEFROMCAPTURE` 排除在截图外，想留「带批注的证据图」必须自己 `overlay.render(&pm)` 再叠到截图上（`shot_annotated*.png` 就是这么来的）
  - 自测点击是真实 `SendInput`，会移动真实鼠标；沙箱窗口必须置顶并 `activateWindow()`，否则可能点到别的窗口
  - GUI 子系统的 exe 想在 PowerShell 里看 stdout：`Start-Process -RedirectStandardOutput/-RedirectStandardError` 重定向到文件再读
  - 本地 mock「视觉模型」的坐标靠 URL query（`?nx=&ny=`）传，因为真实视觉模型的坐标本来是从截图里算的
  - 本机是 125% 缩放：物理 1920×1080 对应 Qt 逻辑 1536×864（dpr 1.25）。`window.move(1000,240)` 这种「按物理像素想当然」的摆位会把窗口推到屏幕外；`QWidget::grab()` 返回的是设备像素（1050×655 逻辑 → 1313×819 像素）
  - `QPlainTextEdit` 也能 `appendHtml()` 做彩色日志；`toPlainText()` 仍能取到纯文本，自检按纯文本断言即可
  - `findChild<QPushButton*>(objectName)` 找不到时返回空、`pauseBtn->text()` 变空串——给控件设 objectName 后记得和自检里用的名字一致（曾把 `cuPauseBtn` 写成 `pauseBtn` 导致 `ui.controls_reset` 失败）
  - 会话目录用秒级时间戳命名：同一秒内连开两场任务会写进同一个目录（events 混在一起）；现在 `startTask` 检测到目录已存在就加 `-2/-3` 后缀
  - `ScreenOverlay::compositeOnto()` 要在 overlay 自己的逻辑尺寸画布上调用 `paintInk()` 再整体缩放到物理截屏上，不能直接拿物理尺寸画（`paintInk` 用的是 widget 的 `width()/height()`）
  - 软暂停只拦「输入类」动作还不够：如果暂停期间模型回的是纯批注，原来的 `onLlmFinished` 仍会 `settleTimer->start()` 进入下一步（继续发截图+模型请求），现在暂停时 `softPause(true)` 会停掉 settle 计时器且 `nextStep/onLlmFinished` 在暂停中直接 return，只等 `softPause(false)` 重启
  - 任务结束后批注不会自己消失（默认 `ttl` 不自动清）：需要 `scheduleOverlayCleanup()` 在 `finish/stopTask` 后延迟 2 秒 `clearAll()+hide()`；延迟回调必须带 epoch 守卫，否则上一场的清理会把下一场刚画的批注清掉
  - `test1.clicks` 在结果 JSON 里是「写 JSON 时」的累计值（=2，含测试 2 的点击），容易误读成测试 1 点了两次；断言单场点击次数要用当场取样的 `t1.button_clicked` detail 或该场 `events.jsonl` 的 `input.injected` 条数
  - DeepSeek 官方 API 里「DeepSeek-V4.1-Flash」的 model id 是 `deepseek-flash`（不是 `deepseek-ai/DeepSeek-V4.1-Flash`，后者是 SiliconFlow 的命名），`deepseek-chat` 不支持图片；`/user/balance` 显示 `is_available=false` 时 chat 接口会直接回 `HTTP 402 Payment Required`（不是重试类错误，OpenAIChatClient 不重试、直接给出清晰失败信息）
  - `QNetworkReply::abort()` 触发的 `finished` 与用户 `abort()`（停止任务）要区分：前者 `m_timedOut=true` 走「超时」路径（可重试），后者先置空 `m_reply` 让回调直接忽略；重试只能在本轮还没收到任何正文时做，否则会重复执行动作
  - 把窗口「顶到前台」别在 `bringToFront()` 里调 `setWindowFlags()` / Qt `show()`：Qt 会重建/重排窗口，实测沙箱输入框从 y=635 漂到 y=1257（屏外），后面的真实点击/拖拽全落空。改成纯 Win32：`SetWindowPos(HWND_TOPMOST, SWP_NOMOVE|SWP_NOSIZE|SWP_SHOWWINDOW)` → 轻敲一下 Alt 解除前台锁 → `SetForegroundWindow/BringWindowToTop` → `SetActiveWindow` + `raise()/activateWindow()`
  - 给容器 QWidget `setStyleSheet("background: transparent")` 会级联覆盖所有子按钮的背景（HUD 的圆形渐变麦克风按钮只剩一个纯文字/图标）；改用 objectName 作用域样式，或者对普通 QWidget 干脆不设（默认就不画背景）
  - 界面里不要用 emoji：Qt 在 Windows 会把暂停/设置/麦克风/对勾/警告等彩色 emoji 渲染得大小、基线不齐，且和深色 UI 风格冲突。现已全部换成中文文字或简单符号（暂停/继续/设置/麦/停/免/成功/失败/完成：/出错：/播报：）；自检也按纯文本断言
  - 同一台机器跑多个 VoiceChat 实例时，正在跑任务的旧实例会占着全局 Esc 热键（`RegisterHotKey(VK_ESCAPE)`），导致新实例的 `ui.esc_hotkey_registered_during_task` 失败；自检前先退出其它实例并保持桌面空闲
  - 用户正在运行的 `build\VoiceChat.exe` 会锁住 exe：这时 `cmake --build build` 会 `LNK1104` 且旧 exe 被删掉。改到 `build_next` 之类独立目录构建，等旧实例退出后再复制替换
  - HUD 气泡用 `QLabel` 固定宽度 + `setWordWrap(true)` 时，必须 `ensurePolished()` 后用控件自己的字体量 `heightForWidth()` 并 `setFixedHeight(h+4)`，否则长句会被裁掉最后一个字（自检加 `ui.hud_bubbles_not_clipped` 看门）
  - 自检里批量清理气泡用 `deleteLater()` 时，占位 QLabel 不能一起删：否则成员指针悬空，下次刷新对话时访问崩溃（0xC0000005，UI 自检 exit=-1073741819）；占位控件要复用/重新插回 layout
  - 真实视觉模型单步可能思考 10~25s：批注默认 `ttl=8000` 会在任务中途过期消失（实测 circle 8s 后没了，`live.overlay_ink`/`live.annotated_png` 正确判 FAIL）；默认改为 60s，任务结束仍由 loop 延迟 2s 统一清理
  - 真实鼠标自检会被用户操作抢焦点（首击被吞）：拖动前 `focusEdit()` 把键盘焦点给输入框；drag/点击用例没命中时重跑一次并如实写「第 N 次尝试成功」，不要静默当通过
  - 模拟系统级 Esc 热键验证：`PostThreadMessageW(GetCurrentThreadId(), WM_HOTKEY, WPARAM(0x5643), LPARAM(0x1B))` 会作为线程消息进入 Qt 事件循环，被 `GlobalEscHotkey::nativeEventFilter` 当成真实热键处理（滚动到任务窗口无关）
