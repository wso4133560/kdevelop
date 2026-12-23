[CmdletBinding()]
param(
    [string]$InstallTree = "C:\tmp\kdevelop-native-msvc-install",
    [string]$QtDir = "C:\Qt\6.11.0\msvc2022_64",
    [string]$CraftRoot = "C:\CraftRoot",
    [string]$RiscvToolkitDir = "",
    [string]$ThuCompilerDir = "",
    [string]$ThuCompilerMingwRuntimeDir = "",
    [string]$QtRuntimeOverrideDir = "",
    [string]$QtDeclarativeOverrideDir = "",
    [string]$QtMultimediaOverrideDir = "",
    [string]$MsvcDebugRuntimeDir = "",
    [string]$UcrtDebugRuntimeDir = "",
    [string]$OutputRoot = "D:\tmp\kdevelop-native-installer",
    [string]$InstallerName = "RRISE-Setup.exe",
    [switch]$SkipWindeployQt,
    [switch]$SkipLauncherBuild,
    [switch]$SkipSystemQtKf6Overrides,
    [switch]$Win7Compatible,
    [switch]$SkipNsis,
    [switch]$ValidateOnly
)

$ErrorActionPreference = "Stop"
$OutputRoot = [IO.Path]::GetFullPath($OutputRoot)
if ($Win7Compatible) {
    # The normal Qt/KF6 files come from the build host. Win7 packages must
    # replace them with the separately validated compatibility runtime and
    # must not reintroduce the system-KF6 override path.
    $SkipSystemQtKf6Overrides = $true
}

function Require-Path([string]$Path, [string]$Description) {
    if (-not (Test-Path -LiteralPath $Path)) {
        throw "$Description not found: $Path"
    }
}

function Import-VisualStudioEnvironment {
    if (Get-Command cl.exe -ErrorAction SilentlyContinue) {
        return
    }

    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    Require-Path $vswhere "vswhere.exe"

    $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vsPath) {
        throw "Visual Studio C++ tools were not found."
    }

    $devCmd = Join-Path $vsPath "Common7\Tools\VsDevCmd.bat"
    Require-Path $devCmd "VsDevCmd.bat"

    $envLines = cmd /c "`"$devCmd`" -arch=amd64 -host_arch=amd64 >nul && set"
    foreach ($line in $envLines) {
        $idx = $line.IndexOf("=")
        if ($idx -gt 0) {
            [Environment]::SetEnvironmentVariable($line.Substring(0, $idx), $line.Substring($idx + 1), "Process")
        }
    }
}

function Remove-DirectoryInside([string]$Directory, [string]$ExpectedParent) {
    # Packaging cleanup is restricted to the output root. This prevents a
    # malformed staging path from turning a recursive delete into data loss.
    $fullDirectory = [IO.Path]::GetFullPath($Directory)
    $fullParent = [IO.Path]::GetFullPath($ExpectedParent)
    if (-not $fullDirectory.StartsWith($fullParent, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to remove path outside output root: $fullDirectory"
    }
    if (Test-Path -LiteralPath $fullDirectory) {
        Remove-Item -LiteralPath $fullDirectory -Recurse -Force
    }
}

function Copy-CraftRuntimeDlls([string]$SourceBin, [string]$DestBin) {
    $skip = @(
        "Qt6*.dll"
    )

    Get-ChildItem -LiteralPath $SourceBin -Filter "*.dll" | ForEach-Object {
        $name = $_.Name
        foreach ($pattern in $skip) {
            if ($name -like $pattern) {
                return
            }
        }

        $target = Join-Path $DestBin $name
        if (-not (Test-Path -LiteralPath $target)) {
            Copy-Item -LiteralPath $_.FullName -Destination $target
        }
    }
}

function Copy-KioRuntime([string]$CraftRoot, [string]$PayloadRoot) {
    $workerSource = Join-Path $CraftRoot "bin\kioworker.exe"
    $kioPluginSource = Join-Path $CraftRoot "plugins\kf6\kio"
    Require-Path $workerSource "KIO worker executable"
    Require-Path (Join-Path $kioPluginSource "kio_file.dll") "KIO local-file worker plugin"

    $payloadBin = Join-Path $PayloadRoot "bin"
    Copy-Item -LiteralPath $workerSource -Destination (Join-Path $payloadBin "kioworker.exe") -Force

    foreach ($pluginGroup in @("kio", "kio_dnd", "urifilters")) {
        $sourceDir = Join-Path $CraftRoot ("plugins\kf6\{0}" -f $pluginGroup)
        if (-not (Test-Path -LiteralPath $sourceDir)) {
            if ($pluginGroup -eq "kio") {
                throw "Required KIO plugin directory not found: $sourceDir"
            }
            continue
        }

        $destinationDir = Join-Path $PayloadRoot ("lib\plugins\kf6\{0}" -f $pluginGroup)
        New-Item -ItemType Directory -Force -Path $destinationDir | Out-Null
        Get-ChildItem -LiteralPath $sourceDir -Filter "*.dll" -File | ForEach-Object {
            Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $destinationDir $_.Name) -Force
        }
    }
}

function Copy-SystemQtKf6Overrides([string]$SourceBin, [string]$DestBin) {
    if (-not (Test-Path -LiteralPath $SourceBin)) {
        Write-Warning "System Qt KF6 override directory not found: $SourceBin"
        return
    }

    $overrideDlls = @(
        "KF6WidgetsAddons.dll",
        "KF6SonnetCore.dll",
        "KF6SonnetUi.dll",
        "KF6SyntaxHighlighting.dll",
        "KF6TextEditor.dll",
        "KF6BreezeIcons.dll",
        "KF6IconThemes.dll",
        "KF6ColorScheme.dll",
        "KF6XmlGui.dll"
    )

    foreach ($dll in $overrideDlls) {
        $source = Join-Path $SourceBin $dll
        if (-not (Test-Path -LiteralPath $source)) {
            throw "Required system Qt KF6 override DLL not found: $source"
        }

        Copy-Item -LiteralPath $source -Destination (Join-Path $DestBin $dll) -Force
    }
}

function Copy-QtRuntimeDlls([string]$QtBin, [string]$DestBin) {
    $dlls = @(
        "Qt6TextToSpeech.dll",
        "Qt6Multimedia.dll",
        "Qt6MultimediaWidgets.dll"
    )

    foreach ($dll in $dlls) {
        $source = Join-Path $QtBin $dll
        if (Test-Path -LiteralPath $source) {
            Copy-Item -LiteralPath $source -Destination (Join-Path $DestBin $dll) -Force
        } else {
            Write-Warning "Optional Qt runtime DLL not found: $source"
        }
    }
}

function Remove-StaleSystemIcuCopy([string]$PayloadBin) {
    # Older staging/install trees may contain a copy of the Windows system
    # ICU forwarder. windeployqt tries to update that file with --force and
    # emits a misleading replacement warning. Remove only an exact duplicate
    # so the deployment tool can copy the dependency into a clean destination.
    $payloadIcu = Join-Path $PayloadBin "icuuc.dll"
    $systemRoot = $env:SystemRoot
    if ([string]::IsNullOrWhiteSpace($systemRoot)) {
        $systemRoot = $env:WINDIR
    }
    if ([string]::IsNullOrWhiteSpace($systemRoot)) {
        return
    }

    $systemIcu = Join-Path $systemRoot "System32\icuuc.dll"
    if (-not (Test-Path -LiteralPath $payloadIcu) -or -not (Test-Path -LiteralPath $systemIcu)) {
        return
    }

    $payloadHash = (Get-FileHash -LiteralPath $payloadIcu -Algorithm SHA256).Hash
    $systemHash = (Get-FileHash -LiteralPath $systemIcu -Algorithm SHA256).Hash
    if ($payloadHash -eq $systemHash) {
        Remove-Item -LiteralPath $payloadIcu -Force
        Write-Host "Removed stale system ICU copy before windeployqt."
    }
}

function Copy-ReleaseDlls([string]$SourceBin, [string]$DestBin, [string]$Pattern = "*.dll") {
    # A trailing 'd' identifies a debug DLL. Do not ship it beside a release
    # executable: the debug/release CRT mismatch can surface as startup errors.
    Require-Path $SourceBin "Runtime override bin directory"
    New-Item -ItemType Directory -Force -Path $DestBin | Out-Null

    Get-ChildItem -LiteralPath $SourceBin -Filter $Pattern -File | ForEach-Object {
        $baseName = $_.BaseName
        $releasePeer = ""
        if ($baseName.EndsWith("d", [StringComparison]::Ordinal)) {
            $releasePeer = Join-Path $SourceBin ($baseName.Substring(0, $baseName.Length - 1) + $_.Extension)
        }
        if ($releasePeer -and (Test-Path -LiteralPath $releasePeer)) {
            return
        }

        Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $DestBin $_.Name) -Force
    }
}

function Copy-DebugMsvcRuntime([string]$MsvcDebugRuntimeDir, [string]$UcrtDebugRuntimeDir, [string]$DestBin) {
    Require-Path $MsvcDebugRuntimeDir "MSVC debug runtime directory"
    Require-Path $UcrtDebugRuntimeDir "UCRT debug runtime directory"
    New-Item -ItemType Directory -Force -Path $DestBin | Out-Null

    foreach ($dll in @("vcruntime140_1d.dll", "msvcp140d.dll", "vcruntime140d.dll")) {
        $source = Join-Path $MsvcDebugRuntimeDir $dll
        Require-Path $source "MSVC debug runtime $dll"
        Copy-Item -LiteralPath $source -Destination (Join-Path $DestBin $dll) -Force
    }

    $ucrtSource = Join-Path $UcrtDebugRuntimeDir "ucrtbased.dll"
    Require-Path $ucrtSource "UCRT debug runtime ucrtbased.dll"
    Copy-Item -LiteralPath $ucrtSource -Destination (Join-Path $DestBin "ucrtbased.dll") -Force
}

function Copy-QtModuleOverride([string]$ModuleRoot, [string]$DestBin, [switch]$IncludeQml) {
    $sourceBin = Join-Path $ModuleRoot "bin"
    Copy-ReleaseDlls $sourceBin $DestBin "Qt6*.dll"

    if ($IncludeQml) {
        $sourceQml = Join-Path $ModuleRoot "qml"
        Require-Path $sourceQml "Qt module QML directory"
        $destQml = Join-Path $DestBin "qml"
        New-Item -ItemType Directory -Force -Path $destQml | Out-Null
        Copy-Item -Path (Join-Path $sourceQml "*") -Destination $destQml -Recurse -Force
    }
}

function Remove-Win7IncompatibleOptionalRuntime([string]$PayloadRoot) {
    # These optional files depend on APIs newer than Windows 7. Qt may load
    # them opportunistically, so removing them is safer than leaving an
    # incompatible plugin in the discovery path.
    $relativePaths = @(
        "bin\dxcompiler.dll",
        "bin\dxil.dll",
        "bin\gettextlib-0-22-3.dll",
        "bin\gettextsrc-0-22-3.dll",
        "bin\vccorlib140.dll",
        "bin\texttospeech\qtexttospeech_winrt.dll",
        "bin\platforms\qdirect2d.dll",
        "bin\styles\qmodernwindowsstyle.dll"
    )

    foreach ($relativePath in $relativePaths) {
        $path = Join-Path $PayloadRoot $relativePath
        if (Test-Path -LiteralPath $path) {
            Remove-Item -LiteralPath $path -Force
        }
    }
}

function Copy-QtPluginType([string]$QtDir, [string]$DestBin, [string]$PluginType) {
    $sourceDir = Join-Path $QtDir "plugins\$PluginType"
    if (-not (Test-Path -LiteralPath $sourceDir)) {
        Write-Warning "Optional Qt plugin directory not found: $sourceDir"
        return
    }

    $destDir = Join-Path $DestBin $PluginType
    New-Item -ItemType Directory -Force -Path $destDir | Out-Null

    Get-ChildItem -LiteralPath $sourceDir -Filter "*.dll" -File | Where-Object {
        $_.BaseName -notlike "*d"
    } | ForEach-Object {
        Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $destDir $_.Name) -Force
    }
}

function Write-RrisePackageInfo([string]$AppRoot, [string]$RepoRoot) {
    $infoDir = Join-Path $AppRoot "bin\data\rrise"
    New-Item -ItemType Directory -Force -Path $infoDir | Out-Null

    $gitCommit = ""
    try {
        $gitCommit = (& git -C $RepoRoot rev-parse --short=12 HEAD 2>$null).Trim()
        if ($LASTEXITCODE -ne 0) {
            $gitCommit = ""
        }
    } catch {
        $gitCommit = ""
    }

    $packageDate = Get-Date
    $packageVersion = $packageDate.ToString("yyyy.MM.dd")
    $packageTime = $packageDate.ToString("yyyy-MM-dd HH:mm:ss zzz")
    $packageTimeUtc = $packageDate.ToUniversalTime().ToString("yyyy-MM-ddTHH:mm:ssZ")
    $content = @(
        "[Package]",
        "Version=$packageVersion",
        "Time=$packageTime",
        "TimeUtc=$packageTimeUtc",
        "GitCommit=$gitCommit"
    )
    Set-Content -LiteralPath (Join-Path $infoDir "package-info.ini") -Value $content -Encoding ASCII
}

function Update-ThuCompilerScripts([string]$ThuCompilerRoot) {
    $compileBat = Join-Path $ThuCompilerRoot "compile.bat"
    Require-Path $compileBat "THU compiler compile.bat"

    $content = Get-Content -LiteralPath $compileBat -Raw
    $compilerPathPattern = 'set "compiler_path=[^"]*"'
    if ([regex]::Matches($content, $compilerPathPattern).Count -ne 1) {
        throw "Unsupported THU compiler compile.bat: expected one compiler_path assignment."
    }
    $replacement = @'
set "compiler_path=%~dp0"
for %%I in ("%compiler_path%.") do set "compiler_path=%%~fI"
'@
    $content = [regex]::Replace($content, $compilerPathPattern, $replacement, 1)
    # A subsequent copy/rename must not mask a failed FFTmain invocation.
    $fftInvocation = '(?im)^[ \t]*"%FFT_COMPILER%"[ \t]+--type[ \t]+I?FFT[^\r\n]*'
    if ([regex]::Matches($content, $fftInvocation).Count -ne 2) {
        throw "Unsupported THU compiler compile.bat: expected FFT and IFFT invocations."
    }
    $content = [regex]::Replace($content, $fftInvocation, {
        param($match)
        $match.Value.TrimEnd() + "`r`n" + '    if not "!errorlevel!"=="0" exit /b !errorlevel!'
    })
    $localSourceReplacement = @'
            set "local_source=__rrise_thu_%%~na%%~xa"
            copy /y "%%a" "!local_source!" > nul
            if errorlevel 1 (
                echo ERROR: failed to copy "%%a" to working directory!
                exit /b 1
            )
            call "%MIDDLE%" "!local_source!" "!bitcode_file!"$1
            set "middle_exit=!errorlevel!"
            if exist "!local_source!" del /f /q "!local_source!"
            if !middle_exit! neq 0 exit /b !middle_exit!
'@
    $content = [regex]::Replace(
        $content,
        'call "%MIDDLE%" "%%a" "!bitcode_file!"([^\r\n]*)',
        $localSourceReplacement,
        1
    )
    $texConvertorReplacement = @'
            if exist "ConfigPack.h" del /f /q "ConfigPack.h"
            if exist "ConfigPack_sw.txt" del /f /q "ConfigPack_sw.txt"
            set "tex_convertor_log=!file_name_without_ext!_tex_convertor.log"
            "%TEX_CONVERTOR%" -no_run -hw  Schedule.tex > "!tex_convertor_log!" 2>&1
            if not "!errorlevel!"=="0" exit /b !errorlevel!
            if not exist "ConfigPack.h" ping -n 2 127.0.0.1 > nul
            if not exist "ConfigPack.h" (
                echo WARN: "ConfigPack.h" is not generated, retrying tex convertor...
                "%TEX_CONVERTOR%" -no_run -hw  Schedule.tex >> "!tex_convertor_log!" 2>&1
                if not "!errorlevel!"=="0" exit /b !errorlevel!
                if not exist "ConfigPack.h" ping -n 2 127.0.0.1 > nul
            )
'@
    $content = [regex]::Replace(
        $content,
        '"%TEX_CONVERTOR%" -no_run -hw\s+Schedule\.tex',
        $texConvertorReplacement
    )
    $configPackReplacement = @'
if exist "ConfigPack.h" (
                ren ConfigPack.h  "!result_config!"
            ) else (
                echo ERROR: "ConfigPack.h" is not generated!
                exit /b 1
            )
'@
    $content = [regex]::Replace(
        $content,
        'if exist "ConfigPack\.h" \(\s*ren ConfigPack\.h\s+"!result_config!"\s*\)',
        $configPackReplacement
    )
    $fftConfigPackReplacement = @'
            if exist "ConfigPack.h" (
                ren ConfigPack.h "!result_config!"
            ) else (
                echo ERROR: "ConfigPack.h" is not generated!
                exit /b 1
            )
'@
    $content = [regex]::Replace(
        $content,
        '(?m)^ {12}ren ConfigPack\.h\s+"!result_config!"\s*$',
        $fftConfigPackReplacement
    )
    if ($content -match '[A-Za-z]:\\.*thu-compiler') {
        throw "THU compiler compile.bat still contains an absolute compiler path after rewriting."
    }
    Set-Content -LiteralPath $compileBat -Value $content -NoNewline -Encoding ASCII
}

function Test-ThuCompilerMingwRuntimeDir([string]$RuntimeDir) {
    if ([string]::IsNullOrWhiteSpace($RuntimeDir) -or -not (Test-Path -LiteralPath $RuntimeDir)) {
        return $false
    }

    $required = @("libstdc++-6.dll", "libgcc_s_seh-1.dll", "libwinpthread-1.dll")
    foreach ($dll in $required) {
        if (-not (Test-Path -LiteralPath (Join-Path $RuntimeDir $dll))) {
            return $false
        }
    }
    return $true
}

function Test-ThuCompilerTexConvertorRuntimeDir([string]$ThuCompilerRoot, [string]$RuntimeDir) {
    if (-not (Test-ThuCompilerMingwRuntimeDir $RuntimeDir)) {
        return $false
    }

    $texConvertorExe = Join-Path $ThuCompilerRoot "tex-convertor\GReP-Simulator.exe"
    if (-not (Test-Path -LiteralPath $texConvertorExe)) {
        Write-Warning "THU compiler runtime probe cannot find GReP-Simulator.exe: $texConvertorExe"
        return $false
    }

    $probeDir = Join-Path $env:TEMP ("rrise-thu-tex-runtime-probe-{0}-{1}" -f $PID, ([Guid]::NewGuid().ToString("N")))
    New-Item -ItemType Directory -Force -Path $probeDir | Out-Null
    try {
        Copy-Item -LiteralPath $texConvertorExe -Destination (Join-Path $probeDir "GReP-Simulator.exe") -Force
        foreach ($dll in @("libstdc++-6.dll", "libgcc_s_seh-1.dll", "libwinpthread-1.dll")) {
            Copy-Item -LiteralPath (Join-Path $RuntimeDir $dll) -Destination (Join-Path $probeDir $dll) -Force
        }

        Push-Location $probeDir
        try {
            $probeLog = Join-Path $probeDir "probe.log"
            & cmd.exe /d /s /c '"GReP-Simulator.exe" -no_run -hw "__rrise_missing_probe__.tex" > "probe.log" 2>&1'
            $exitCode = $LASTEXITCODE
        } finally {
            Pop-Location
        }

        if ($exitCode -eq -1073741511 -or $exitCode -eq -1073741515) {
            Write-Warning "THU compiler runtime probe failed for $RuntimeDir with Windows loader exit code $exitCode."
            return $false
        }

        return $true
    } catch {
        Write-Warning "THU compiler runtime probe failed for $RuntimeDir`: $($_.Exception.Message)"
        return $false
    } finally {
        Remove-Item -LiteralPath $probeDir -Recurse -Force -ErrorAction SilentlyContinue
    }
}

function Resolve-ThuCompilerMingwRuntimeDir([string]$ThuCompilerRoot, [string]$ExplicitRuntimeDir) {
    if (-not [string]::IsNullOrWhiteSpace($ExplicitRuntimeDir)) {
        $full = [IO.Path]::GetFullPath($ExplicitRuntimeDir)
        if (Test-ThuCompilerTexConvertorRuntimeDir $ThuCompilerRoot $full) {
            return $full
        }
        throw "THU compiler MinGW runtime directory is missing required DLLs or is incompatible with GReP-Simulator.exe: $full"
    }

    $thuParent = [IO.Path]::GetFullPath((Join-Path $ThuCompilerRoot ".."))
    $thuGrandParent = [IO.Path]::GetFullPath((Join-Path $ThuCompilerRoot "..\.."))
    $knownReleaseRuntime = "docs-for-thu-compiler-ReleaseV0.1\docs-for-thu-compiler-ReleaseV0.1\x86_64-8.1.0-release-posix-seh-rt_v6-rev0\mingw64\bin"
    $candidates = @(
        (Join-Path $ThuCompilerRoot "tex-convertor"),
        (Join-Path $ThuCompilerRoot "mingw64\bin"),
        (Join-Path $ThuCompilerRoot "runtime\mingw64\bin"),
        (Join-Path "C:\code\compiler" $knownReleaseRuntime),
        (Join-Path "C:\code" $knownReleaseRuntime),
        (Join-Path $thuParent $knownReleaseRuntime),
        (Join-Path $thuGrandParent $knownReleaseRuntime)
    )

    foreach ($candidate in $candidates) {
        $full = [IO.Path]::GetFullPath($candidate)
        if (Test-ThuCompilerTexConvertorRuntimeDir $ThuCompilerRoot $full) {
            return $full
        } elseif (Test-ThuCompilerMingwRuntimeDir $full) {
            Write-Warning "Skipping incompatible THU compiler MinGW runtime: $full"
        }
    }

    $whereOutput = & where.exe libstdc++-6.dll 2>$null
    foreach ($libstdcpp in $whereOutput) {
        $candidate = Split-Path -Parent $libstdcpp
        if (Test-ThuCompilerTexConvertorRuntimeDir $ThuCompilerRoot $candidate) {
            return [IO.Path]::GetFullPath($candidate)
        } elseif (Test-ThuCompilerMingwRuntimeDir $candidate) {
            Write-Warning "Skipping incompatible THU compiler MinGW runtime: $candidate"
        }
    }

    throw "Unable to find THU compiler MinGW runtime DLLs compatible with GReP-Simulator.exe. Pass -ThuCompilerMingwRuntimeDir with a directory containing compatible libstdc++-6.dll, libgcc_s_seh-1.dll and libwinpthread-1.dll."
}

function Copy-ThuCompilerMingwRuntimeDlls([string]$ThuCompilerRoot, [string]$RuntimeDir) {
    $texConvertorDir = Join-Path $ThuCompilerRoot "tex-convertor"
    Require-Path $texConvertorDir "THU compiler tex-convertor directory"

    foreach ($dll in @("libstdc++-6.dll", "libgcc_s_seh-1.dll", "libwinpthread-1.dll")) {
        Copy-Item -LiteralPath (Join-Path $RuntimeDir $dll) -Destination (Join-Path $texConvertorDir $dll) -Force
    }
}

function Install-RiscvToolchainAliases([string]$ToolkitRoot) {
    $toolchainBin = Join-Path $ToolkitRoot "compiler\CKV2ElfMinilib_V3.10.29\bin"
    Require-Path $toolchainBin "RISC-V toolkit compiler bin directory"

    $tools = @(
        "addr2line",
        "ar",
        "as",
        "c++",
        "c++filt",
        "cpp",
        "elfedit",
        "g++",
        "gcc",
        "gcc-6.3.0",
        "gcc-ar",
        "gcc-nm",
        "gcc-ranlib",
        "gcov",
        "gcov-tool",
        "gdb",
        "gprof",
        "ld",
        "ld.bfd",
        "nm",
        "objcopy",
        "objdump",
        "ranlib",
        "readelf",
        "size",
        "strings",
        "strip"
    )

    foreach ($tool in $tools) {
        $source = Join-Path $toolchainBin ("csky-elfabiv2-{0}.exe" -f $tool)
        $dest = Join-Path $toolchainBin ("riscv-elfabiv2-{0}.exe" -f $tool)
        if (Test-Path -LiteralPath $source) {
            Copy-Item -LiteralPath $source -Destination $dest -Force
        }
    }
}

function Copy-HicolorIconThemeIndex([string]$SourceBin, [string]$PayloadRoot) {
    $source = Join-Path $SourceBin "data\icons\hicolor\index.theme"
    Require-Path $source "hicolor icon theme index"

    $destDir = Join-Path $PayloadRoot "bin\data\icons\hicolor"
    New-Item -ItemType Directory -Force -Path $destDir | Out-Null
    Copy-Item -LiteralPath $source -Destination (Join-Path $destDir "index.theme") -Force
}

function Copy-Kf6ZhCnTranslations([string]$CraftRoot, [string]$PayloadRoot) {
    $sourceDir = Join-Path $CraftRoot "bin\data\locale\zh_CN\LC_MESSAGES"
    if (-not (Test-Path -LiteralPath $sourceDir)) {
        Write-Warning "KF6 zh_CN translation directory not found: $sourceDir"
        return
    }

    $destDir = Join-Path $PayloadRoot "bin\data\locale\zh_CN\LC_MESSAGES"
    New-Item -ItemType Directory -Force -Path $destDir | Out-Null

    $catalogs = @(
        "kcolorscheme6.mo",
        "kconfigwidgets6.mo",
        "kiconthemes6.mo",
        "kio6.mo",
        "kparts6.mo",
        "ktexteditor6.mo",
        "kxmlgui6.mo"
    )

    foreach ($catalog in $catalogs) {
        $source = Join-Path $sourceDir $catalog
        if (Test-Path -LiteralPath $source) {
            Copy-Item -LiteralPath $source -Destination (Join-Path $destDir $catalog) -Force
        } else {
            Write-Warning "Optional KF6 zh_CN translation not found: $source"
        }
    }
}

function Remove-RriseDisabledPlugins([string]$PayloadRoot) {
    $plugins = @(
        "lib\plugins\kdevplatform\66\kdevandroid.dll",
        "lib\plugins\kdevplatform\66\kdevcraft.dll"
    )

    foreach ($plugin in $plugins) {
        $path = Join-Path $PayloadRoot $plugin
        if (Test-Path -LiteralPath $path) {
            Remove-Item -LiteralPath $path -Force
        }
    }
}

function Remove-RriseStaleTemplateArchives([string]$PayloadRoot) {
    $archives = @(
        "bin\data\kdevappwizard\templates\riscv_ifft_layout.tar.bz2"
    )

    foreach ($archive in $archives) {
        $path = Join-Path $PayloadRoot $archive
        if (Test-Path -LiteralPath $path) {
            Remove-Item -LiteralPath $path -Force
        }
    }
}

function Install-RriseTemplateDescriptions([string]$PayloadRoot) {
    $templateRoot = Join-Path $PayloadRoot "bin\data\kdevappwizard"
    $archive = Join-Path $templateRoot "templates\riscv_layout.tar.bz2"
    Require-Path $archive "RISC-V template archive"

    $descriptionDir = Join-Path $templateRoot "template_descriptions"
    New-Item -ItemType Directory -Force -Path $descriptionDir | Out-Null

    $tempDir = Join-Path $OutputRoot "template-description-extract"
    Remove-DirectoryInside $tempDir $OutputRoot
    New-Item -ItemType Directory -Force -Path $tempDir | Out-Null

    tar -xjf $archive -C $tempDir riscv_layout.kdevtemplate
    Copy-Item -LiteralPath (Join-Path $tempDir "riscv_layout.kdevtemplate") `
        -Destination (Join-Path $descriptionDir "riscv_layout.kdevtemplate") -Force
}

function Find-MakeNsis {
    $cmd = Get-Command makensis.exe -ErrorAction SilentlyContinue
    if ($cmd) {
        return $cmd.Source
    }

    $candidates = @(
        "${env:ProgramFiles(x86)}\NSIS\makensis.exe",
        "${env:ProgramFiles(x86)}\NSIS\Bin\makensis.exe",
        "$env:ProgramFiles\NSIS\makensis.exe",
        "$env:ProgramFiles\NSIS\Bin\makensis.exe"
    )

    foreach ($candidate in $candidates) {
        if ($candidate -and (Test-Path -LiteralPath $candidate)) {
            return $candidate
        }
    }

    return $null
}

function New-IcoFromSvg([string]$SvgPath, [string]$IcoPath, [string]$QtDir, [string]$BuildDir) {
    Import-VisualStudioEnvironment

    $sourcePath = Join-Path $BuildDir "svg-to-ico.cpp"
    $toolPath = Join-Path $BuildDir "svg-to-ico.exe"
    $source = @'
#include <QBuffer>
#include <QByteArray>
#include <QDataStream>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QRect>
#include <QStringList>
#include <QSvgRenderer>
#include <QVector>

static bool isNearWhite(QRgb pixel)
{
    return qAlpha(pixel) > 0 && qRed(pixel) >= 245 && qGreen(pixel) >= 245 && qBlue(pixel) >= 245;
}

static void makeWhiteTransparent(QImage &image)
{
    image = image.convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < image.height(); ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            if (isNearWhite(line[x])) {
                line[x] = qRgba(255, 255, 255, 0);
            }
        }
    }
}

static QRect opaqueBounds(const QImage &image)
{
    int left = image.width();
    int top = image.height();
    int right = -1;
    int bottom = -1;

    for (int y = 0; y < image.height(); ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            if (qAlpha(line[x]) > 8) {
                left = qMin(left, x);
                top = qMin(top, y);
                right = qMax(right, x);
                bottom = qMax(bottom, y);
            }
        }
    }

    if (right < left || bottom < top) {
        return image.rect();
    }
    return QRect(left, top, right - left + 1, bottom - top + 1);
}

static QImage renderCroppedSource(QSvgRenderer &renderer)
{
    QSizeF viewSize = renderer.viewBoxF().size();
    if (viewSize.width() <= 0 || viewSize.height() <= 0) {
        viewSize = QSizeF(2048, 2048);
    }

    const int maxSide = 2048;
    const qreal scale = maxSide / qMax(viewSize.width(), viewSize.height());
    const QSize rasterSize(qMax(1, int(viewSize.width() * scale)), qMax(1, int(viewSize.height() * scale)));

    QImage image(rasterSize, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    renderer.render(&painter);
    painter.end();

    makeWhiteTransparent(image);
    return image.copy(opaqueBounds(image));
}

static QImage makeIconImage(const QImage &source, int size)
{
    QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);

    const int padding = qMax(0, size / 32);
    const QSize targetBox(qMax(1, size - padding * 2), qMax(1, size - padding * 2));
    QSize scaled = source.size();
    scaled.scale(targetBox, Qt::KeepAspectRatio);

    const QRect target((size - scaled.width()) / 2, (size - scaled.height()) / 2, scaled.width(), scaled.height());

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(target, source);
    painter.end();

    return image;
}

static void writeIconEntry(QDataStream &out, int size, const QByteArray &png, quint32 offset)
{
    out << quint8(size == 256 ? 0 : size);
    out << quint8(size == 256 ? 0 : size);
    out << quint8(0);
    out << quint8(0);
    out << quint16(1);
    out << quint16(32);
    out << quint32(png.size());
    out << offset;
}

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.size() != 3) {
        return 2;
    }

    QSvgRenderer renderer(args.at(1));
    if (!renderer.isValid()) {
        return 3;
    }

    const QVector<int> sizes = {256, 128, 64, 48, 32, 16};
    QVector<QByteArray> images;
    const QImage source = renderCroppedSource(renderer);
    for (const int size : sizes) {
        QImage image = makeIconImage(source, size);

        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "PNG");
        images.append(png);
    }

    QFile output(args.at(2));
    if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return 4;
    }

    QDataStream out(&output);
    out.setByteOrder(QDataStream::LittleEndian);
    out << quint16(0) << quint16(1) << quint16(images.size());

    quint32 offset = 6 + images.size() * 16;
    for (int i = 0; i < images.size(); ++i) {
        writeIconEntry(out, sizes[i], images[i], offset);
        offset += images[i].size();
    }
    for (const QByteArray &png : images) {
        output.write(png);
    }

    return 0;
}
'@
    Set-Content -LiteralPath $sourcePath -Value $source -Encoding UTF8

    & cl.exe `
        /nologo `
        /std:c++17 `
        /Zc:__cplusplus `
        /permissive- `
        /utf-8 `
        /O2 `
        /EHsc `
        "/I$QtDir\include" `
        "/I$QtDir\include\QtCore" `
        "/I$QtDir\include\QtGui" `
        "/I$QtDir\include\QtSvg" `
        "/Fo$(Join-Path $BuildDir "svg-to-ico.obj")" `
        /Fe:$toolPath `
        $sourcePath `
        /link `
        "/LIBPATH:$QtDir\lib" `
        Qt6Core.lib `
        Qt6Gui.lib `
        Qt6Svg.lib
    if ($LASTEXITCODE -ne 0) {
        throw "svg-to-ico build failed with exit code $LASTEXITCODE"
    }

    $oldPath = $env:PATH
    try {
        $env:PATH = "$QtDir\bin;$oldPath"
        & $toolPath $SvgPath $IcoPath
        if ($LASTEXITCODE -ne 0) {
            throw "svg-to-ico failed with exit code $LASTEXITCODE"
        }
    } finally {
        $env:PATH = $oldPath
    }
}

$repoRoot = Resolve-Path (Join-Path $PSScriptRoot "..\..")
$cp210xZip = Join-Path $repoRoot "CP210x_Windows_Drivers.zip"
$logoSvgCandidates = @(Get-ChildItem -LiteralPath (Join-Path $repoRoot "pics") -Filter "*LOGO-*.svg" -File)
if ($logoSvgCandidates.Count -ne 1) {
    throw "Expected exactly one RRISE logo SVG matching pics\*LOGO-*.svg, found $($logoSvgCandidates.Count)."
}
$logoSvg = $logoSvgCandidates[0].FullName
$logoSvgName = $logoSvgCandidates[0].Name
$launcherSource = Join-Path $PSScriptRoot "kdevelop-launcher.cpp"
$nsisScript = Join-Path $PSScriptRoot "kdevelop-installer.nsi"
$rriseLicense = Join-Path $PSScriptRoot "RRISE-LICENSE-zh_CN.txt"
$licenseSourceDir = Join-Path $repoRoot "LICENSES"
$qtBin = Join-Path $QtDir "bin"
$windeployqt = Join-Path $qtBin "windeployqt.exe"
$craftBin = Join-Path $CraftRoot "bin"
$systemQtKf6Bin = "C:\tmp\systemqt-kf6\bin"
if (-not $RiscvToolkitDir) {
    $RiscvToolkitDir = Join-Path ([IO.Path]::GetFullPath((Join-Path $repoRoot ".."))) "riscv_toolkit"
}
if (-not $ThuCompilerDir) {
    $ThuCompilerDir = Join-Path ([IO.Path]::GetFullPath((Join-Path $repoRoot ".."))) "thu-compiler"
}
$helloworldVerifyDir = Join-Path $RiscvToolkitDir "verify\helloworld"

Require-Path $InstallTree "KDevelop install tree"
Require-Path (Join-Path $InstallTree "bin\kdevelop.exe") "kdevelop.exe"
Require-Path $QtDir "Qt directory"
Require-Path $qtBin "Qt bin directory"
Require-Path $windeployqt "windeployqt.exe"
Require-Path $craftBin "Craft bin directory"
Require-Path $RiscvToolkitDir "RISC-V toolkit directory"
Require-Path (Join-Path $helloworldVerifyDir "helloworld.mk") "self-contained helloworld project"
Require-Path (Join-Path $helloworldVerifyDir "platform\ck803\csi_core\include") "helloworld CK803 support headers"
Require-Path (Join-Path $helloworldVerifyDir "platform\rpu\include") "helloworld RPU support headers"
Require-Path (Join-Path $helloworldVerifyDir "lib\libth01A.a") "helloworld support library"
foreach ($legacyVerifyDir in @("ck803_sample", "ifft_project")) {
    $legacyPath = Join-Path $RiscvToolkitDir ("verify\{0}" -f $legacyVerifyDir)
    if (Test-Path -LiteralPath $legacyPath) {
        throw "Legacy toolkit verify directory must be removed before packaging: $legacyPath"
    }
}
Require-Path $ThuCompilerDir "THU compiler directory"
Require-Path (Join-Path $ThuCompilerDir "compile.bat") "THU compiler entry script"
Require-Path (Join-Path $ThuCompilerDir "middle\runopt.bat") "THU compiler middle-end script"
Require-Path (Join-Path $ThuCompilerDir "backend\THUmain.exe") "THU compiler backend"
Require-Path (Join-Path $ThuCompilerDir "backend\FFTmain.exe") "THU FFT compiler"
Require-Path (Join-Path $ThuCompilerDir "llvm\bin\clang++.exe") "THU clang frontend"
Require-Path (Join-Path $ThuCompilerDir "llvm\bin\opt.exe") "THU LLVM optimizer"
Require-Path (Join-Path $ThuCompilerDir "tex-convertor\GReP-Simulator.exe") "THU tex convertor"
Require-Path $cp210xZip "CP210x driver zip"
Require-Path $logoSvg "RRISE logo"
Require-Path $launcherSource "Launcher source"
Require-Path $nsisScript "NSIS script"
Require-Path $rriseLicense "RRISE Chinese license"
Require-Path $licenseSourceDir "Repository license directory"
if ($Win7Compatible -and (-not $QtRuntimeOverrideDir -or -not $QtDeclarativeOverrideDir -or -not $QtMultimediaOverrideDir)) {
    throw "Win7Compatible requires QtRuntimeOverrideDir, QtDeclarativeOverrideDir, and QtMultimediaOverrideDir."
}
if ($QtRuntimeOverrideDir) {
    Require-Path (Join-Path $QtRuntimeOverrideDir "Qt6Core.dll") "Qt runtime override Qt6Core.dll"
    Require-Path (Join-Path $QtRuntimeOverrideDir "Qt6Gui.dll") "Qt runtime override Qt6Gui.dll"
    Require-Path (Join-Path $QtRuntimeOverrideDir "vcruntime140.dll") "Qt runtime override vcruntime140.dll"
    Require-Path (Join-Path $QtRuntimeOverrideDir "msvcp140.dll") "Qt runtime override msvcp140.dll"
}
if ($QtDeclarativeOverrideDir) {
    Require-Path (Join-Path $QtDeclarativeOverrideDir "bin\Qt6Quick.dll") "Qt Declarative override Qt6Quick.dll"
    Require-Path (Join-Path $QtDeclarativeOverrideDir "bin\Qt6QuickWidgets.dll") "Qt Declarative override Qt6QuickWidgets.dll"
    Require-Path (Join-Path $QtDeclarativeOverrideDir "qml") "Qt Declarative override QML directory"
}
if ($QtMultimediaOverrideDir) {
    Require-Path (Join-Path $QtMultimediaOverrideDir "bin\Qt6Multimedia.dll") "Qt Multimedia override Qt6Multimedia.dll"
}

if ($ValidateOnly) {
    Write-Host "Validation passed."
    return
}

$stagingRoot = Join-Path $OutputRoot "staging"
$appPayload = Join-Path $stagingRoot "app"
$driverPayload = Join-Path $stagingRoot "drivers\CP210x"
$licensePayload = Join-Path $stagingRoot "licenses"
$artifactDir = Join-Path $OutputRoot "artifacts"
$installerPath = Join-Path $artifactDir $InstallerName

New-Item -ItemType Directory -Force -Path $OutputRoot | Out-Null
Remove-DirectoryInside $stagingRoot $OutputRoot
New-Item -ItemType Directory -Force -Path $appPayload, $driverPayload, $licensePayload, $artifactDir | Out-Null

Write-Host "Copying KDevelop install tree..."
Copy-Item -Path (Join-Path $InstallTree "*") -Destination $appPayload -Recurse -Force
Get-ChildItem -LiteralPath $appPayload -Recurse -File | ForEach-Object {
    if ($_.IsReadOnly) {
        $_.IsReadOnly = $false
    }
}

Write-Host "Removing RRISE-disabled KDevelop plugins..."
Remove-RriseDisabledPlugins $appPayload
Remove-RriseStaleTemplateArchives $appPayload
Install-RriseTemplateDescriptions $appPayload
Write-RrisePackageInfo $appPayload $repoRoot

Write-Host "Copying RISC-V toolkit..."
$toolkitPayload = Join-Path $appPayload "riscv_toolkit"
New-Item -ItemType Directory -Force -Path $toolkitPayload | Out-Null
Copy-Item -Path (Join-Path $RiscvToolkitDir "*") -Destination $toolkitPayload -Recurse -Force
$helloworldPayload = Join-Path $toolkitPayload "verify\helloworld"
foreach ($generatedDirectory in @("Obj", "Lst")) {
    Remove-DirectoryInside (Join-Path $helloworldPayload $generatedDirectory) $toolkitPayload
}
Get-ChildItem -LiteralPath $toolkitPayload -Recurse -File | ForEach-Object {
    if ($_.IsReadOnly) {
        $_.IsReadOnly = $false
    }
}
Install-RiscvToolchainAliases $toolkitPayload

Write-Host "Copying THU compiler..."
$thuCompilerPayload = Join-Path $appPayload "thu-compiler"
New-Item -ItemType Directory -Force -Path $thuCompilerPayload | Out-Null
Copy-Item -Path (Join-Path $ThuCompilerDir "*") -Destination $thuCompilerPayload -Recurse -Force
Get-ChildItem -LiteralPath $thuCompilerPayload -Recurse -File | ForEach-Object {
    if ($_.IsReadOnly) {
        $_.IsReadOnly = $false
    }
}
$thuCompilerRuntimeDir = Resolve-ThuCompilerMingwRuntimeDir $ThuCompilerDir $ThuCompilerMingwRuntimeDir
Write-Host "Copying THU compiler MinGW runtime from $thuCompilerRuntimeDir..."
Copy-ThuCompilerMingwRuntimeDlls $thuCompilerPayload $thuCompilerRuntimeDir
Update-ThuCompilerScripts $thuCompilerPayload

Write-Host "Copying RRISE logo..."
$appPics = Join-Path $appPayload "pics"
New-Item -ItemType Directory -Force -Path $appPics | Out-Null
Copy-Item -LiteralPath $logoSvg -Destination (Join-Path $appPics $logoSvgName) -Force
New-IcoFromSvg $logoSvg (Join-Path $appPics "rrise-logo.ico") $QtDir $artifactDir

if (-not $SkipWindeployQt) {
    Write-Host "Deploying Qt runtime with windeployqt..."
    Remove-StaleSystemIcuCopy (Join-Path $appPayload "bin")
    $windeployStdout = Join-Path $artifactDir "windeployqt.stdout.log"
    $windeployStderr = Join-Path $artifactDir "windeployqt.stderr.log"
    $windeployProcess = Start-Process -FilePath $windeployqt `
        -ArgumentList @(
            "--release",
            "--compiler-runtime",
            # Staging is recreated from the install tree for every package.
            # The explicit runtime override steps below handle intentional
            # replacements; forcing every dependency makes windeployqt try to
            # replace the read-only system ICU forwarder repeatedly.
            "--ignore-library-errors",
            "--skip-plugin-types", "position,qmltooling,generic",
            "--add-plugin-types", "sqldrivers",
            "--dir", (Join-Path $appPayload "bin"),
            (Join-Path $appPayload "bin\kdevelop.exe")
        ) `
        -NoNewWindow -Wait -PassThru `
        -RedirectStandardOutput $windeployStdout `
        -RedirectStandardError $windeployStderr
    if (Test-Path -LiteralPath $windeployStdout) {
        Get-Content -LiteralPath $windeployStdout | ForEach-Object { Write-Host $_ }
    }
    if (Test-Path -LiteralPath $windeployStderr) {
        Get-Content -LiteralPath $windeployStderr | ForEach-Object { Write-Host $_ }
    }
    if ($windeployProcess.ExitCode -ne 0) {
        throw "windeployqt failed with exit code $($windeployProcess.ExitCode)"
    }
}

Write-Host "Copying extra Qt runtime modules..."
Copy-QtRuntimeDlls $qtBin (Join-Path $appPayload "bin")
Copy-QtPluginType $QtDir (Join-Path $appPayload "bin") "texttospeech"
Copy-QtPluginType $QtDir (Join-Path $appPayload "bin") "multimedia"

Write-Host "Copying non-Qt Craft runtime DLLs..."
Copy-CraftRuntimeDlls $craftBin (Join-Path $appPayload "bin")
Write-Host "Copying KIO worker runtime..."
Copy-KioRuntime $CraftRoot $appPayload
Write-Host "Copying hicolor icon theme index..."
Copy-HicolorIconThemeIndex $craftBin $appPayload
Write-Host "Copying KF6 zh_CN translations..."
Copy-Kf6ZhCnTranslations $CraftRoot $appPayload
if ($SkipSystemQtKf6Overrides) {
    Write-Host "Skipping system Qt KF6 runtime overrides..."
} else {
    Write-Host "Overriding selected KF6 runtime DLLs with system Qt builds..."
    Copy-SystemQtKf6Overrides $systemQtKf6Bin (Join-Path $appPayload "bin")
}

$payloadBin = Join-Path $appPayload "bin"
if ($MsvcDebugRuntimeDir -or $UcrtDebugRuntimeDir) {
    Write-Host "Copying requested MSVC/UCRT debug runtime DLLs..."
    Copy-DebugMsvcRuntime $MsvcDebugRuntimeDir $UcrtDebugRuntimeDir $payloadBin
}
if ($QtRuntimeOverrideDir) {
    Write-Host "Applying Qt and MSVC runtime overrides from $QtRuntimeOverrideDir..."
    Copy-ReleaseDlls $QtRuntimeOverrideDir $payloadBin
}
if ($QtDeclarativeOverrideDir) {
    Write-Host "Applying Qt Declarative runtime overrides from $QtDeclarativeOverrideDir..."
    Copy-QtModuleOverride $QtDeclarativeOverrideDir $payloadBin -IncludeQml
}
if ($QtMultimediaOverrideDir) {
    Write-Host "Applying Qt Multimedia runtime overrides from $QtMultimediaOverrideDir..."
    Copy-QtModuleOverride $QtMultimediaOverrideDir $payloadBin
}
if ($Win7Compatible) {
    Write-Host "Removing optional runtime files that require Windows 8 or later..."
    # Apply this final pruning after all runtime copies so a compatibility
    # override cannot be accidentally shadowed by a host-side deployment.
    Remove-Win7IncompatibleOptionalRuntime $appPayload
}

Write-Host "Copying RRISE license files..."
Copy-Item -Path (Join-Path $licenseSourceDir "*") -Destination $licensePayload -Recurse -Force
Copy-Item -LiteralPath $rriseLicense -Destination (Join-Path $licensePayload "RRISE-LICENSE-zh_CN.txt") -Force

Write-Host "Expanding CP210x driver package..."
Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::ExtractToDirectory($cp210xZip, $driverPayload)

if (-not $SkipLauncherBuild) {
    Write-Host "Building launcher..."
    Import-VisualStudioEnvironment
    $launcherExe = Join-Path $appPayload "KDevelop.exe"
    $launcherObj = Join-Path $artifactDir "kdevelop-launcher.obj"
    & cl.exe /nologo /std:c++17 /O2 /DUNICODE /D_UNICODE /EHsc /Fo:$launcherObj /Fe:$launcherExe $launcherSource /link /SUBSYSTEM:WINDOWS shell32.lib user32.lib
    if ($LASTEXITCODE -ne 0) {
        throw "Launcher build failed with exit code $LASTEXITCODE"
    }
} else {
    Write-Warning "Skipping launcher build. The installer shortcut expects app\KDevelop.exe."
}

if (-not $SkipNsis) {
    $makensis = Find-MakeNsis
    if (-not $makensis) {
        throw "makensis.exe was not found. Install NSIS 3.x or rerun with -SkipNsis to prepare staging only."
    }

    Write-Host "Building NSIS installer..."
    & $makensis "/DAPP_SOURCE=$stagingRoot" "/DOUTFILE=$installerPath" $nsisScript
    if ($LASTEXITCODE -ne 0) {
        throw "makensis failed with exit code $LASTEXITCODE"
    }
}

Write-Host "Staging directory: $stagingRoot"
if (Test-Path -LiteralPath $installerPath) {
    Write-Host "Installer: $installerPath"
}
