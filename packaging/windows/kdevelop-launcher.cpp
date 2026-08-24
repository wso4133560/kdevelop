#include <windows.h>
#include <shellapi.h>

#include <string>
#include <vector>

static std::wstring dirname(std::wstring path)
{
    const auto slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) {
        return L".";
    }
    return path.substr(0, slash);
}

static std::wstring quoteArg(const std::wstring &arg)
{
    if (arg.empty()) {
        return L"\"\"";
    }

    bool needsQuotes = false;
    for (const auto ch : arg) {
        if (ch == L' ' || ch == L'\t' || ch == L'"') {
            needsQuotes = true;
            break;
        }
    }
    if (!needsQuotes) {
        return arg;
    }

    std::wstring out = L"\"";
    unsigned backslashes = 0;
    for (const auto ch : arg) {
        if (ch == L'\\') {
            ++backslashes;
        } else if (ch == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(ch);
            backslashes = 0;
        } else {
            out.append(backslashes, L'\\');
            backslashes = 0;
            out.push_back(ch);
        }
    }
    out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

static std::wstring getEnv(const wchar_t *name)
{
    DWORD size = GetEnvironmentVariableW(name, nullptr, 0);
    if (size == 0) {
        return {};
    }

    std::wstring value(size, L'\0');
    DWORD written = GetEnvironmentVariableW(name, value.data(), size);
    value.resize(written);
    return value;
}

static void appendEnv(const wchar_t *name, const std::wstring &suffix)
{
    const auto current = getEnv(name);
    if (current.empty()) {
        SetEnvironmentVariableW(name, suffix.c_str());
    } else {
        SetEnvironmentVariableW(name, (current + L";" + suffix).c_str());
    }
}

static bool envEnabled(const wchar_t *name)
{
    const auto value = getEnv(name);
    return value == L"1" || value == L"true" || value == L"TRUE" || value == L"yes" || value == L"YES";
}

static bool queryWindowsVersion(OSVERSIONINFOW &version)
{
    using RtlGetVersionFunction = LONG(WINAPI *)(OSVERSIONINFOW *);

    const auto ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) {
        return false;
    }

    const auto rtlGetVersion = reinterpret_cast<RtlGetVersionFunction>(GetProcAddress(ntdll, "RtlGetVersion"));
    if (!rtlGetVersion) {
        return false;
    }

    version = {};
    version.dwOSVersionInfoSize = sizeof(version);
    return rtlGetVersion(&version) == 0;
}

static void writeLauncherLog(const std::wstring &root,
                             const std::wstring &launcherLocalAppData,
                             const OSVERSIONINFOW &version,
                             bool versionAvailable,
                             bool win7SafeMode,
                             bool optionalPluginsDisabled)
{
    auto localAppData = launcherLocalAppData;
    if (localAppData.empty()) {
        localAppData = getEnv(L"TEMP");
    }
    if (localAppData.empty()) {
        return;
    }

    const auto rriseDir = localAppData + L"\\RRISE";
    const auto logDir = rriseDir + L"\\logs";
    CreateDirectoryW(rriseDir.c_str(), nullptr);
    CreateDirectoryW(logDir.c_str(), nullptr);

    std::wstring contents = L"LauncherRoot=" + root + L"\r\n";
    if (versionAvailable) {
        contents += L"WindowsVersion=" + std::to_wstring(version.dwMajorVersion) + L"."
            + std::to_wstring(version.dwMinorVersion) + L"." + std::to_wstring(version.dwBuildNumber) + L"\r\n";
    } else {
        contents += L"WindowsVersion=unknown\r\n";
    }
    contents += std::wstring(L"Win7SafeMode=") + (win7SafeMode ? L"1\r\n" : L"0\r\n");
    contents += std::wstring(L"OptionalPluginsDisabled=") + (optionalPluginsDisabled ? L"1\r\n" : L"0\r\n");
    contents += L"QT_QPA_PLATFORM=" + getEnv(L"QT_QPA_PLATFORM") + L"\r\n";
    contents += L"QT_STYLE_OVERRIDE=" + getEnv(L"QT_STYLE_OVERRIDE") + L"\r\n";
    contents += L"QT_OPENGL=" + getEnv(L"QT_OPENGL") + L"\r\n";
    contents += L"KDEV_DISABLE_PLUGINS=" + getEnv(L"KDEV_DISABLE_PLUGINS") + L"\r\n";
    contents += L"LOCALAPPDATA=" + getEnv(L"LOCALAPPDATA") + L"\r\n";
    contents += std::wstring(L"ProcessPriority=") + (win7SafeMode ? L"below-normal\r\n" : L"normal\r\n");

    const auto logPath = logDir + L"\\launcher.log";
    const auto file = CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return;
    }

    const int utf8Size = WideCharToMultiByte(CP_UTF8, 0, contents.c_str(), static_cast<int>(contents.size()), nullptr, 0, nullptr, nullptr);
    if (utf8Size > 0) {
        std::string utf8(static_cast<size_t>(utf8Size), '\0');
        WideCharToMultiByte(CP_UTF8, 0, contents.c_str(), static_cast<int>(contents.size()), utf8.data(), utf8Size, nullptr, nullptr);
        DWORD written = 0;
        WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    }
    CloseHandle(file);
}

static int showError(const std::wstring &message)
{
    MessageBoxW(nullptr, message.c_str(), L"RRISE Launcher", MB_ICONERROR | MB_OK);
    return 1;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    wchar_t launcherPath[MAX_PATH];
    const DWORD pathLen = GetModuleFileNameW(nullptr, launcherPath, MAX_PATH);
    if (pathLen == 0 || pathLen == MAX_PATH) {
        return showError(L"Unable to locate launcher path.");
    }

    const std::wstring root = dirname(launcherPath);
    const std::wstring binDir = root + L"\\bin";
    const std::wstring toolkitRoot = root + L"\\riscv_toolkit";
    const std::wstring thuCompilerRoot = root + L"\\thu-compiler";
    const std::wstring kdevelopExe = binDir + L"\\kdevelop.exe";
    const std::wstring launcherLocalAppData = getEnv(L"LOCALAPPDATA");

    if (GetFileAttributesW(kdevelopExe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return showError(L"Cannot find " + kdevelopExe);
    }

    appendEnv(L"PATH", binDir);
    SetEnvironmentVariableW(L"RRISE_TOOLKIT_ROOT", toolkitRoot.c_str());
    SetEnvironmentVariableW(L"THU_COMPILER_ROOT", thuCompilerRoot.c_str());
    SetEnvironmentVariableW(L"KDEDIRS", root.c_str());
    SetEnvironmentVariableW(L"XDG_DATA_DIRS", (binDir + L"\\data;" + root + L"\\share").c_str());
    SetEnvironmentVariableW(L"XDG_CONFIG_DIRS", (root + L"\\etc\\xdg").c_str());
    SetEnvironmentVariableW(L"QT_PLUGIN_PATH", (binDir + L";" + root + L"\\lib\\plugins").c_str());
    SetEnvironmentVariableW(L"QML2_IMPORT_PATH", (binDir + L"\\qml;" + root + L"\\lib\\qml").c_str());
    SetEnvironmentVariableW(L"QT_QUICK_CONTROLS_STYLE_PATH",
                            (binDir + L"\\qml\\QtQuick\\Controls.2;" + root + L"\\lib\\qml\\QtQuick\\Controls.2").c_str());

    OSVERSIONINFOW windowsVersion{};
    const bool versionAvailable = queryWindowsVersion(windowsVersion);
    const bool isWindows7 = versionAvailable && windowsVersion.dwMajorVersion == 6 && windowsVersion.dwMinorVersion == 1;
    const bool win7SafeMode = envEnabled(L"RRISE_FORCE_WIN7_SAFE_MODE")
        || (isWindows7 && !envEnabled(L"RRISE_WIN7_FULL_UI"));
    const bool disableOptionalPlugins = win7SafeMode && envEnabled(L"RRISE_WIN7_DISABLE_OPTIONAL_PLUGINS");
    if (win7SafeMode) {
        // Select conservative Qt rendering before KDevelop creates any GUI
        // objects. This avoids Win7 graphics-driver freezes in Qt Quick.
        SetEnvironmentVariableW(L"QT_QPA_PLATFORM", L"windows");
        SetEnvironmentVariableW(L"QT_STYLE_OVERRIDE", L"windows");
        SetEnvironmentVariableW(L"QT_OPENGL", L"software");
        SetEnvironmentVariableW(L"QT_QUICK_BACKEND", L"software");
        SetEnvironmentVariableW(L"QSG_RENDER_LOOP", L"basic");
        SetEnvironmentVariableW(L"RRISE_WIN7_SAFE_MODE", L"1");
        if (disableOptionalPlugins) {
            // Keep an emergency escape hatch for diagnosing a plugin that is
            // incompatible with a particular Win7 graphics/Qt combination.
            appendEnv(L"KDEV_DISABLE_PLUGINS", L"kdevthucompiler;kdevserialmonitor;KDevWelcomePage;kdevclangsupport");
        }
    }
    writeLauncherLog(root, launcherLocalAppData, windowsVersion, versionAvailable, win7SafeMode, disableOptionalPlugins);

    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) {
        return showError(L"Unable to parse command line.");
    }

    std::wstring commandLine = quoteArg(kdevelopExe);
    // Forward all user arguments unchanged; the launcher only supplies the
    // compatibility environment and must remain transparent to project paths.
    for (int i = 1; i < argc; ++i) {
        commandLine += L" ";
        commandLine += quoteArg(argv[i]);
    }
    LocalFree(argv);

    STARTUPINFOW startupInfo{};
    startupInfo.cb = sizeof(startupInfo);

    PROCESS_INFORMATION processInfo{};
    std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
    mutableCommand.push_back(L'\0');

    const DWORD creationFlags = win7SafeMode ? BELOW_NORMAL_PRIORITY_CLASS : 0;
    if (!CreateProcessW(kdevelopExe.c_str(),
                        mutableCommand.data(),
                        nullptr,
                        nullptr,
                        FALSE,
                        creationFlags,
                        nullptr,
                        root.c_str(),
                        &startupInfo,
                        &processInfo)) {
        return showError(L"Unable to start " + kdevelopExe);
    }

    CloseHandle(processInfo.hThread);
    CloseHandle(processInfo.hProcess);
    return 0;
}
