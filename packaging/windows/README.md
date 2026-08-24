# Windows installer packaging

This directory contains the custom Windows installer flow for the native MSVC + system Qt build.

## Goal

Produce a single installer exe that:

- installs the prepared KDevelop runtime tree,
- bundles Qt/KF/Craft runtime dependencies so users do not configure Qt environment variables manually,
- displays the Chinese RRISE main-program license and installs the complete license texts under `licenses\`,
- installs the bundled CK-Link debug drivers for T-Head DebugServer,
- provides a selectable CP210x USB-to-UART driver component,
- installs `pics\清科芯擎LOGO-中英文组合-黑.svg` and uses a generated `pics\rrise-logo.ico` for the installer, shortcuts, and uninstall entry,
- creates shortcuts that start `KDevelop.exe`, a launcher that sets process-local runtime paths before starting `bin\kdevelop.exe`.

## Prerequisites

- Native install tree: `C:\tmp\kdevelop-native-msvc-install`
- Qt: `C:\Qt\6.11.0\msvc2022_64`
- Craft runtime DLL source: `C:\CraftRoot\bin`
- RISC-V toolkit directory: `D:\code\kdevelop-commit\riscv_toolkit`
- CP210x driver zip in the repository root: `CP210x_Windows_Drivers.zip`
- Visual Studio C++ build tools, for compiling `KDevelop.exe` launcher
- NSIS 3.x, for producing the final installer exe

## Build staging and installer

```powershell
.\packaging\windows\package-native-msvc-systemqt.ps1
```

Override the toolkit source directory if needed:

```powershell
.\packaging\windows\package-native-msvc-systemqt.ps1 -RiscvToolkitDir D:\path\to\riscv_toolkit
```

Default output:

- staging tree: `D:\tmp\kdevelop-native-installer\staging`
- installer exe: `D:\tmp\kdevelop-native-installer\artifacts\RRISE-Setup.exe`

If NSIS is not installed yet, prepare and inspect staging only:

```powershell
.\packaging\windows\package-native-msvc-systemqt.ps1 -SkipNsis
```

Quick prerequisite check:

```powershell
.\packaging\windows\package-native-msvc-systemqt.ps1 -ValidateOnly
```

## Windows 7 package

The Windows 7 package must use a Qt 6.8.3 compatibility build throughout. Build the RRISE install tree against the same Craft root with WebEngine disabled, then rebuild Qt Declarative and Qt Multimedia against that patched Qt base.

```powershell
.\packaging\windows\package-native-msvc-systemqt.ps1 `
    -InstallTree C:\tmp\rrise-win7-install `
    -QtDir C:\CraftRootWin7 `
    -CraftRoot C:\CraftRootWin7 `
    -QtRuntimeOverrideDir D:\path\to\qt6-win7-6.8.3\runtime `
    -QtDeclarativeOverrideDir C:\path\to\qtdeclarative-stage `
    -QtMultimediaOverrideDir C:\path\to\qtmultimedia-stage `
    -OutputRoot D:\tmp\rrise-win7-installer `
    -InstallerName RRISE-Setup-Win7.exe `
    -Win7Compatible
```

`-Win7Compatible` requires all three override directories, skips KF6 DLLs built against the normal system Qt, and removes optional WinRT/DXC, Direct2D platform, and modern Windows style runtime files that are unsuitable for the compatibility build. The Win7 Craft build of libarchive must define `_WIN32_WINNT=0x0601` and `WINVER=0x0601`.

On Windows 7, the launcher enables a conservative startup profile: the built-in Windows widget style, software graphics, the basic Qt Quick render loop, a dedicated `rrise-win7-safe` IDE session, and below-normal process priority. The THU Compiler, Serial Port, welcome-page, Clang support, and debugger plugins remain available in this profile. The detected OS and applied settings are recorded in `%LOCALAPPDATA%\RRISE\logs\launcher.log`. `RRISE_FORCE_WIN7_SAFE_MODE=1` enables this profile on another Windows version for testing; `RRISE_WIN7_FULL_UI=1` disables it on Windows 7 for controlled diagnosis. If a specific Win7 installation has a plugin compatibility problem, `RRISE_WIN7_DISABLE_OPTIONAL_PLUGINS=1` can be set before launch as an emergency diagnostic switch; it is not enabled by default.

In the Win7 safe profile, `CommandExecutor` uses native `CreateProcessW` with shareable stdout/stderr file handles and polls the process handle. This works around the overlapped-pipe notification problem in the Win7 Qt compatibility build while keeping compiler output visible in the Build view. Normal Windows builds continue to use the regular Qt/KProcess path.

## Runtime layout

The packaged app root contains `KDevelop.exe`. This is not the real KDevelop binary; it is a small launcher. It starts `bin\kdevelop.exe` with process-local values for:

- `PATH`
- `KDEDIRS`
- `XDG_DATA_DIRS`
- `XDG_CONFIG_DIRS`
- `QT_PLUGIN_PATH`
- `QML2_IMPORT_PATH`
- `QT_QUICK_CONTROLS_STYLE_PATH`

These variables are not written globally to the user machine.

The packaged app root also contains `riscv_toolkit\`, so templates can reference a stable installed path such as `C:\Program Files\RRISE\riscv_toolkit`.

The package copies `kioworker.exe` plus the `kf6\kio`, `kf6\kio_dnd`, and `kf6\urifilters` plugin groups from Craft. These files are required for local project-directory enumeration; omitting them leaves project opening blocked in a synchronous KIO job and makes Build appear to do nothing.

The installer stages each bundled CK-Link INF under `riscv_toolkit\debugger\T-HeadDebugServer_V5.16.6\drivers` separately. Windows 10 build 14393 and later use `pnputil /add-driver /install`. Automatic CK-Link driver installation is disabled on Windows 7 because the payload contains mutually exclusive legacy `libusb0`, `libusbK`, and WinUSB driver families; importing all of them can destabilize the Windows 7 USB stack. A Win7 preflight prompt requires the user to disconnect CK-Link and reboot before installation. The driver files remain installed with RRISE so an administrator can select the INF matching the connected CK-Link generation after verifying that the IDE starts normally. Driver installation details are written to `%ProgramData%\RRISE\logs\cklink-driver-install.log` (or `%TEMP%\RRISE-cklink-driver-install.log` if the shared log directory cannot be created).

## CP210x driver option

The NSIS script exposes `CP210x USB-to-UART driver` as an optional component. When selected, the installer extracts the CP210x driver files and runs the x64 or x86 Silicon Labs installer according to the target OS.
The Silicon Labs license remains part of that optional driver payload and is not used as the RRISE main-program license page.
