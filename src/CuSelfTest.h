#pragma once

#include <QStringList>

// --cu-selftest：computer-use 离线端到端自检（不需要联网/不需要大模型）
//   1) 起一个沙箱窗口（含一个目标按钮）
//   2) 用 mock 模型回复驱动真实的 ComputerUseLoop：截图 → 解析 DSL → SendInput 点击 → 批注层画圈/文字 → 下一步 → done
//   3) 验证：按钮真的被点到、批注层有内容、会话存储文件齐全
//   4) 验证语音双工语义：运行时 softPause(true) → 动作排队且不点击；softPause(false) → 恢复并完成
//   5) 结果写到 <voicechat>/evindence/e2e/（截图、events.jsonl、history.txt、cu_selftest_result.json）
int runComputerUseSelfTest(const QStringList &args);

// --cu-net-selftest [url]：走真实 HTTP(SSE) 的端到端自检，配 tools/chatprobe/mock_cu_server.py 当「视觉模型」
//   验证 vision payload（image_url: data:image/jpeg;base64,...）、SSE 半行缓冲、动作执行与再截屏。
//   结果写到 <voicechat>/evindence/e2e/cu_netselftest_result.json 等。
int runComputerUseNetSelfTest(const QStringList &args);

// --cu-ui-selftest [url]：主窗口(GUI)级端到端自检
//   真实构造 MainWindow → 通过环境变量钩子指向本地 mock 视觉模型并预置勾选「屏幕操作」→
//   submitText() 提交任务 → askModel 分支 → ComputerUseLoop → 沙箱按钮被点中/批注层有笔迹/动作日志与聊天区有输出。
//   结果写到 <voicechat>/evindence/e2e/cu_uiselftest_result.json 等。
int runComputerUseUiSelfTest(const QStringList &args);

// --cu-live-selftest [endpoint] [model] [apikey]：真实视觉大模型联网端到端自检（不 mock）
//   真实 MainWindow 同款 loop（ComputerUseLoop + OpenAIChatClient，非流式 mock）把一个自测沙箱窗口
//   （左上角置顶，含蓝色「目标按钮 · Target」）交给真实的视觉模型（如 DeepSeek-V4.1-Flash / deepseek-flash，input_modalities=text,image），
//   由模型自己看截图、算归一化坐标、决定 circle/click/label/done；自检验证：按钮真的被点到（SendInput）、
//   批注层有内容、多步完成、会话存储齐全、任务结束后批注自动清除。
//   apikey 也可用环境变量 VOICECHAT_LLM_APIKEY 传入；结果写到 <voicechat>/evindence/e2e/cu_liveselftest_result.json 等。
int runComputerUseLiveSelfTest(const QStringList &args);