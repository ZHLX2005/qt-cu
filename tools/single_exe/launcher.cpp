// VoiceChat 单文件启动器：把完整便携包（VoiceChat.exe + Qt 运行库 + 插件 + 说明 + 模板配置）
// 作为 RCDATA 资源嵌在本 exe 里。首次运行/版本更新时用系统自带 tar.exe 解压到
// %LOCALAPPDATA%\VoiceChat-Portable\app 并启动 VoiceChat.exe，其余参数原样转发（如 --hud）。
#include <windows.h>

#include <string>
#include <vector>

namespace {

std::wstring dirOf(const std::wstring &path)
{
    const size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? L"." : path.substr(0, p);
}

bool exists(const std::wstring &path)
{
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::string readText(const std::wstring &path)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return std::string();
    char buf[256];
    DWORD n = 0;
    std::string s;
    while (ReadFile(h, buf, sizeof(buf), &n, nullptr) && n > 0)
        s.append(buf, n);
    CloseHandle(h);
    return s;
}

bool writeAll(const std::wstring &path, const void *data, size_t size)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    const char *p = static_cast<const char *>(data);
    size_t left = size;
    bool ok = true;
    while (left > 0) {
        DWORD chunk = static_cast<DWORD>(left > 0x100000 ? 0x100000 : left);
        DWORD wrote = 0;
        if (!WriteFile(h, p, chunk, &wrote, nullptr) || wrote != chunk) {
            ok = false;
            break;
        }
        p += chunk;
        left -= chunk;
    }
    CloseHandle(h);
    return ok;
}

bool writeText(const std::wstring &path, const std::string &text)
{
    return writeAll(path, text.data(), text.size());
}

// 运行一个工具并等它结束，隐藏控制台窗口
DWORD runAndWait(const std::wstring &cmd, const std::wstring &cwd)
{
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        cwd.c_str(), &si, &pi))
        return DWORD(-1);
    WaitForSingleObject(pi.hProcess, 180000);
    DWORD code = DWORD(-1);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

std::wstring selfPath()
{
    std::vector<wchar_t> buf(32768);
    DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    return std::wstring(buf.data(), n);
}

std::wstring tailArgs()
{
    const wchar_t *cl = GetCommandLineW();
    if (!cl)
        return std::wstring();
    if (*cl == L'"') {
        ++cl;
        while (*cl && *cl != L'"')
            ++cl;
        if (*cl == L'"')
            ++cl;
    } else {
        while (*cl && *cl != L' ' && *cl != L'\t')
            ++cl;
    }
    return std::wstring(cl);
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int)
{
    wchar_t localApp[32768];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, 32768);
    std::wstring base = (n > 0 ? std::wstring(localApp) : dirOf(selfPath())) + L"\\VoiceChat-Portable";
    std::wstring appDir = base + L"\\app";
    std::wstring appExe = appDir + L"\\VoiceChat.exe";
    std::wstring versionFile = base + L"\\payload-version.txt";
    std::wstring zipPath = base + L"\\payload.zip";

    CreateDirectoryW(base.c_str(), nullptr);
    CreateDirectoryW(appDir.c_str(), nullptr);

    const std::string wantVersion = "20261226-2";
    const bool needExtract = !exists(appExe) || readText(versionFile) != wantVersion;

    if (needExtract) {
        HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(1), RT_RCDATA);
        HGLOBAL mem = res ? LoadResource(nullptr, res) : nullptr;
        const void *data = mem ? LockResource(mem) : nullptr;
        const DWORD size = res ? SizeofResource(nullptr, res) : 0;
        if (!data || size == 0) {
            MessageBoxW(nullptr, L"启动器缺少内嵌程序包，请重新获取 VoiceChat 单文件版。", L"VoiceChat", MB_ICONERROR);
            return 1;
        }
        if (!writeAll(zipPath, data, size)) {
            MessageBoxW(nullptr, L"无法写出临时安装包（请检查磁盘空间/杀毒软件拦截）。", L"VoiceChat", MB_ICONERROR);
            return 1;
        }

        wchar_t sysDir[32768];
        GetSystemDirectoryW(sysDir, 32768);
        const std::wstring tarExe = std::wstring(sysDir) + L"\\tar.exe";
        DWORD rc = runAndWait(L"\"" + tarExe + L"\" -xf \"" + zipPath + L"\" -C \"" + appDir + L"\"", base);

        if (rc != 0 || !exists(appExe)) {
            // 兜底：Windows PowerShell 的 Expand-Archive
            const std::wstring ps = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \"Expand-Archive -LiteralPath '" +
                                     zipPath + L"' -DestinationPath '" + appDir + L"' -Force\"";
            rc = runAndWait(ps, base);
        }
        DeleteFileW(zipPath.c_str());
        if (!exists(appExe)) {
            MessageBoxW(nullptr, L"解压 VoiceChat 程序包失败。请检查杀毒软件是否拦截，或改用便携文件夹版。",
                        L"VoiceChat", MB_ICONERROR);
            return 1;
        }
        // 首次使用：把示例配置复制成 config.ini（不会带上任何人的 key）
        const std::wstring appCfg = appDir + L"\\config.ini";
        if (!exists(appCfg))
            CopyFileW((appDir + L"\\config.ini.example").c_str(), appCfg.c_str(), FALSE);
        writeText(versionFile, wantVersion);
    }

    SetCurrentDirectoryW(appDir.c_str());
    std::wstring cmd = L"\"" + appExe + L"\"";
    const std::wstring args = tailArgs();
    if (!args.empty())
        cmd += L" " + args;

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    if (!CreateProcessW(appExe.c_str(), buf.data(), nullptr, nullptr, FALSE, 0, nullptr, appDir.c_str(), &si, &pi)) {
        MessageBoxW(nullptr, L"启动 VoiceChat 失败（可能被安全软件拦截）。", L"VoiceChat", MB_ICONERROR);
        return 1;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}