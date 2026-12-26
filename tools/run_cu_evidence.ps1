# 一键重跑 computer-use 三类端到端自检，并把全部证据归档到 evindence/e2e。
# 用法（PowerShell 7）：  pwsh -File tools\run_cu_evidence.ps1
# 注意：自检会移动真实鼠标点击屏幕上的沙箱窗口，运行期间请保持桌面空闲（不要移动鼠标/切窗口）。
param(
    [string]$Python = "",
    [string]$Exe = ""
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
if (-not $Exe)    { $Exe = Join-Path $root "build\VoiceChat.exe" }
if (-not $Python) {
    $cand = "C:\\Qt\\sdk\venv\Scripts\python.exe"
    if (Test-Path $cand) { $Python = $cand } else { $Python = "python" }
}
$build = Join-Path $root "build"
$ev = Join-Path $root "evindence\e2e"
$mock = Join-Path $root "tools\chatprobe\mock_cu_server.py"
$url = "http://127.0.0.1:18081/v1/chat/completions"

if (-not (Test-Path $Exe)) { throw "找不到 $Exe，请先构建 VoiceChat" }

Remove-Item $ev -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item (Join-Path $build "runs") -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $ev | Out-Null

function Invoke-VoiceChat([string]$Name, [string[]]$ExtraArgs, [int]$TimeoutMs = 120000) {
    $out = Join-Path $build "$Name`_stdout.txt"
    $err = Join-Path $build "$Name`_stderr.txt"
    Remove-Item $out, $err -ErrorAction SilentlyContinue
    $p = Start-Process -FilePath $Exe -ArgumentList $ExtraArgs -PassThru -RedirectStandardOutput $out -RedirectStandardError $err
    if (-not $p.WaitForExit($TimeoutMs)) { $p.Kill(); throw "$Name 超时" }
    Copy-Item $out (Join-Path $ev "$Name`_stdout.txt") -Force
    $text = Get-Content $out -Encoding UTF8
    $result = ($text | Select-String -Pattern "RESULT:" | Select-Object -Last 1).Line
    Write-Host "[$Name] exit=$($p.ExitCode)  $result"
    return $p.ExitCode
}

# 1) 离线端到端（mock 模型回复；真实截屏 / SendInput 鼠标+键盘 / 批注层 / 会话存储）
$rc = Invoke-VoiceChat "cu_selftest" @("--cu-selftest")

# 2) 真实 HTTP(SSE) 端到端（本地 mock 视觉模型）
$srv = Start-Process -FilePath $Python -ArgumentList $mock, "--port", "18081", "--log", (Join-Path $ev "mock_cu_requests.jsonl") `
    -PassThru -RedirectStandardOutput (Join-Path $build "mock_cu_server_out.txt") -WindowStyle Hidden
Start-Sleep -Milliseconds 2200
try { $rcNet = Invoke-VoiceChat "cu_netselftest" @("--cu-net-selftest", $url) }
finally { Stop-Process -Id $srv.Id -Force -ErrorAction SilentlyContinue }

# 3) 主窗口 GUI 级端到端（真实 MainWindow + 勾选「屏幕操作」+ submitText）
$srv = Start-Process -FilePath $Python -ArgumentList $mock, "--port", "18081", "--log", (Join-Path $ev "mock_cu_ui_requests.jsonl") `
    -PassThru -RedirectStandardOutput (Join-Path $build "mock_cu_server_ui_out.txt") -WindowStyle Hidden
Start-Sleep -Milliseconds 2200
try { $rcUi = Invoke-VoiceChat "cu_uiselftest" @("--cu-ui-selftest", $url) }
finally { Stop-Process -Id $srv.Id -Force -ErrorAction SilentlyContinue }

# 4) 把 --cu-ui-selftest 的会话目录（默认落在 build\runs\<ts>）归档到 evindence\e2e\runs-ui\<ts>
$runs = Join-Path $build "runs"
if (Test-Path $runs) {
    Get-ChildItem $runs -Directory | ForEach-Object { Copy-Item $_.FullName (Join-Path $ev ("runs-ui\" + $_.Name)) -Recurse -Force }
}

# 5) 真实视觉模型联网端到端（可选）：只有设置了环境变量 VOICECHAT_LLM_APIKEY 才跑
#    默认打 DeepSeek 官方 API 的 deepseek-flash（= DeepSeek-V4.1-Flash，input_modalities 含 image）。
#    可用 VOICECHAT_LIVE_ENDPOINT / VOICECHAT_LIVE_MODEL 覆盖：
#      例（SiliconFlow）: VOICECHAT_LIVE_ENDPOINT=https://api.siliconflow.cn/v1/chat/completions  VOICECHAT_LIVE_MODEL=deepseek-ai/DeepSeek-V4.1-Flash
#    失败（如账户余额不足 HTTP 402 / key 无效 401）不影响前三类结果，只把证据（cu_liveselftest_result.json、live_*、runs-live/）写进 evindence\e2e。
$liveNote = "未运行（设置环境变量 VOICECHAT_LLM_APIKEY 后重跑即可）"
if ($env:VOICECHAT_LLM_APIKEY) {
    $liveEndpoint = if ($env:VOICECHAT_LIVE_ENDPOINT) { $env:VOICECHAT_LIVE_ENDPOINT } else { "https://api.deepseek.com/v1/chat/completions" }
    $liveModel = if ($env:VOICECHAT_LIVE_MODEL) { $env:VOICECHAT_LIVE_MODEL } else { "deepseek-flash" }
    $rcLive = Invoke-VoiceChat "cu_liveselftest" @("--cu-live-selftest", $liveEndpoint, $liveModel) 240000
    $liveNote = "exit=$rcLive（真实模型：$liveModel；失败时看 evindence\e2e\cu_liveselftest_result.json）"
}

if ($rc -ne 0 -or $rcNet -ne 0 -or $rcUi -ne 0) { exit 1 }
Write-Host "核心三类全部通过（应为 47/6/27，UI 类含主窗口 13 项 + 全局 Esc 3 项 + 悬浮窗 HUD 11 项）。真实视觉模型联网自检：$liveNote。证据目录：$ev"