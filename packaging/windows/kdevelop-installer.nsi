Unicode true

!include "MUI2.nsh"
!include "x64.nsh"
!include "LogicLib.nsh"
!include "WinVer.nsh"

!ifndef APP_SOURCE
  !error "APP_SOURCE must point to the prepared staging directory."
!endif

!ifndef OUTFILE
  !define OUTFILE "RRISE-Setup.exe"
!endif

!define CKLINK_DRIVER_ROOT "riscv_toolkit\debugger\T-HeadDebugServer_V5.16.6\drivers"

Name "RRISE"
OutFile "${OUTFILE}"
InstallDir "$PROGRAMFILES64\RRISE"
InstallDirRegKey HKLM "Software\KDE e.V.\RRISE" "Install_Dir"
RequestExecutionLevel admin
SetCompressor /SOLID lzma

!define MUI_ABORTWARNING
!define MUI_CUSTOMFUNCTION_ABORT HandleInstallAbort
!define MUI_ICON "${APP_SOURCE}\app\pics\rrise-logo.ico"
!define MUI_UNICON "${APP_SOURCE}\app\pics\rrise-logo.ico"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "${APP_SOURCE}\licenses\RRISE-LICENSE-zh_CN.txt"
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "SimpChinese"
!insertmacro MUI_LANGUAGE "English"

Var RollbackDir
Var RollbackPrepared
Var RollbackPerformed
Var RollbackFailed
Var InstallCommitted
Var HadExistingInstall
Var HadDesktopShortcut
Var HadStartMenuShortcut
Var HadCurrentTemplate
Var HadLegacyTemplate
Var HadInstallRegistry
Var PreviousInstallDir
Var HadUninstallRegistry
Var PreviousDisplayName
Var PreviousDisplayIcon
Var PreviousPublisher
Var PreviousUninstallString
Var MoveSourceDir
Var MoveDestinationDir
Var MoveContentsFailed
Var MoveFindHandle
Var MoveEntry
Var DirectoryHasEntries
Var CkLinkDriverRoot
Var CkLinkLogPath
Var CkLinkLogHandle
Var CkLinkInfPath
Var CkLinkUseModernPnPUtil
Var CkLinkDriverSuccesses
Var CkLinkDriverDeferred
Var CkLinkDriverFailures
Var CkLinkRebootRequired

Function KillDebugServerConsole
  DetailPrint "Stopping DebugServerConsole.exe if it is running..."
  nsExec::ExecToLog '"$SYSDIR\taskkill.exe" /F /IM DebugServerConsole.exe /T'
FunctionEnd

Function CheckRRISEClosed
  nsExec::ExecToStack '"$SYSDIR\cmd.exe" /C tasklist /FI "IMAGENAME eq KDevelop.exe" /NH | findstr /I /C:"KDevelop.exe" >NUL'
  Pop $0
  Pop $1
  ${If} $0 == 0
    MessageBox MB_ICONEXCLAMATION|MB_OK "RRISE 正在运行。请先关闭 RRISE 后再继续安装。"
    Abort
  ${EndIf}
FunctionEnd

Function MoveDirectoryContents
  StrCpy $MoveContentsFailed 0
  CreateDirectory "$MoveDestinationDir"
  ClearErrors
  FindFirst $MoveFindHandle $MoveEntry "$MoveSourceDir\*.*"
  ${If} ${Errors}
    Return
  ${EndIf}

  move_directory_contents_loop:
    StrCmp $MoveEntry "" move_directory_contents_done
    StrCmp $MoveEntry "." move_directory_contents_next
    StrCmp $MoveEntry ".." move_directory_contents_next
    ClearErrors
    Rename "$MoveSourceDir\$MoveEntry" "$MoveDestinationDir\$MoveEntry"
    ${If} ${Errors}
      StrCpy $MoveContentsFailed 1
    ${EndIf}
  move_directory_contents_next:
    ClearErrors
    FindNext $MoveFindHandle $MoveEntry
    ${IfNot} ${Errors}
      Goto move_directory_contents_loop
    ${EndIf}
  move_directory_contents_done:
  FindClose $MoveFindHandle
FunctionEnd

Function CheckDirectoryHasEntries
  StrCpy $DirectoryHasEntries 0
  ClearErrors
  FindFirst $MoveFindHandle $MoveEntry "$INSTDIR\*.*"
  ${If} ${Errors}
    Return
  ${EndIf}

  check_directory_entries_loop:
    StrCmp $MoveEntry "" check_directory_entries_done
    StrCmp $MoveEntry "." check_directory_entries_next
    StrCmp $MoveEntry ".." check_directory_entries_next
    StrCpy $DirectoryHasEntries 1
    Goto check_directory_entries_done
  check_directory_entries_next:
    ClearErrors
    FindNext $MoveFindHandle $MoveEntry
    ${IfNot} ${Errors}
      Goto check_directory_entries_loop
    ${EndIf}
  check_directory_entries_done:
  FindClose $MoveFindHandle
FunctionEnd

Function PrepareInstallRollback
  ; Create a transaction boundary before replacing files. Shortcuts,
  ; templates, registry values, and the existing payload are restored if the
  ; user cancels or any installation step fails.
  StrCpy $RollbackDir "$INSTDIR.rrise-rollback"
  StrCpy $RollbackPrepared 0
  StrCpy $RollbackPerformed 0
  StrCpy $RollbackFailed 0
  StrCpy $InstallCommitted 0
  StrCpy $HadExistingInstall 0
  StrCpy $HadDesktopShortcut 0
  StrCpy $HadStartMenuShortcut 0
  StrCpy $HadCurrentTemplate 0
  StrCpy $HadLegacyTemplate 0
  StrCpy $HadInstallRegistry 0
  StrCpy $HadUninstallRegistry 0

  ; Remove an empty rollback directory left by an interrupted cleanup.
  RMDir "$RollbackDir"
  ${If} ${FileExists} "$RollbackDir\*.*"
    ${If} ${FileExists} "$INSTDIR\*.*"
      MessageBox MB_ICONSTOP|MB_OK "检测到上次安装遗留的回退目录：$RollbackDir。本次安装已停止，以防覆盖可恢复的数据。"
      Abort
    ${EndIf}

    DetailPrint "Restoring a previous interrupted installation..."
    ClearErrors
    Rename "$RollbackDir" "$INSTDIR"
    ${If} ${Errors}
      MessageBox MB_ICONSTOP|MB_OK "无法恢复上次安装的数据：$RollbackDir。本次安装已停止。"
      Abort
    ${EndIf}
  ${EndIf}

  ; A failed uninstall can leave only the debug server files behind. That is
  ; not a usable installation and must not be treated as a rollback source.
  ${If} ${FileExists} "$INSTDIR\*.*"
  ${AndIfNot} ${FileExists} "$INSTDIR\KDevelop.exe"
  ${AndIfNot} ${FileExists} "$INSTDIR\bin\kdevelop.exe"
  ${AndIfNot} ${FileExists} "$INSTDIR\Uninstall.exe"
    DetailPrint "Removing an incomplete RRISE installation directory..."
    SetOutPath "$TEMP"
    RMDir /r "$INSTDIR"
    Call CheckDirectoryHasEntries
    ${If} $DirectoryHasEntries == 1
      MessageBox MB_ICONSTOP|MB_OK "检测到不完整的 RRISE 安装残留，但无法自动清理。请确认调试服务已关闭，并以管理员权限重新运行安装程序。"
      Abort
    ${EndIf}
    RMDir "$INSTDIR"
  ${EndIf}

  InitPluginsDir
  ${If} ${FileExists} "$DESKTOP\RRISE.lnk"
    StrCpy $HadDesktopShortcut 1
    CopyFiles /SILENT "$DESKTOP\RRISE.lnk" "$PLUGINSDIR\previous-desktop.lnk"
    ${IfNot} ${FileExists} "$PLUGINSDIR\previous-desktop.lnk"
      MessageBox MB_ICONSTOP|MB_OK "无法创建桌面快捷方式的回退副本。本次安装已停止。"
      Abort
    ${EndIf}
  ${EndIf}
  ${If} ${FileExists} "$SMPROGRAMS\RRISE\RRISE.lnk"
    StrCpy $HadStartMenuShortcut 1
    CopyFiles /SILENT "$SMPROGRAMS\RRISE\RRISE.lnk" "$PLUGINSDIR\previous-start-menu.lnk"
    ${IfNot} ${FileExists} "$PLUGINSDIR\previous-start-menu.lnk"
      MessageBox MB_ICONSTOP|MB_OK "无法创建开始菜单快捷方式的回退副本。本次安装已停止。"
      Abort
    ${EndIf}
  ${EndIf}
  ${If} ${FileExists} "$LOCALAPPDATA\kdevappwizard\template_descriptions\riscv_layout.kdevtemplate"
    StrCpy $HadCurrentTemplate 1
    CopyFiles /SILENT "$LOCALAPPDATA\kdevappwizard\template_descriptions\riscv_layout.kdevtemplate" "$PLUGINSDIR\previous-riscv-layout.kdevtemplate"
    ${IfNot} ${FileExists} "$PLUGINSDIR\previous-riscv-layout.kdevtemplate"
      MessageBox MB_ICONSTOP|MB_OK "无法创建工程模板配置的回退副本。本次安装已停止。"
      Abort
    ${EndIf}
  ${EndIf}
  ${If} ${FileExists} "$LOCALAPPDATA\kdevappwizard\template_descriptions\riscv_ifft_layout.kdevtemplate"
    StrCpy $HadLegacyTemplate 1
    CopyFiles /SILENT "$LOCALAPPDATA\kdevappwizard\template_descriptions\riscv_ifft_layout.kdevtemplate" "$PLUGINSDIR\previous-riscv-ifft-layout.kdevtemplate"
    ${IfNot} ${FileExists} "$PLUGINSDIR\previous-riscv-ifft-layout.kdevtemplate"
      MessageBox MB_ICONSTOP|MB_OK "无法创建旧工程模板配置的回退副本。本次安装已停止。"
      Abort
    ${EndIf}
  ${EndIf}

  ClearErrors
  ReadRegStr $PreviousInstallDir HKLM "Software\KDE e.V.\RRISE" "Install_Dir"
  ${IfNot} ${Errors}
    StrCpy $HadInstallRegistry 1
  ${EndIf}

  ClearErrors
  ReadRegStr $PreviousDisplayName HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\RRISE" "DisplayName"
  ${IfNot} ${Errors}
    StrCpy $HadUninstallRegistry 1
    ReadRegStr $PreviousDisplayIcon HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\RRISE" "DisplayIcon"
    ReadRegStr $PreviousPublisher HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\RRISE" "Publisher"
    ReadRegStr $PreviousUninstallString HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\RRISE" "UninstallString"
  ${EndIf}

  ${If} ${FileExists} "$INSTDIR\*.*"
    DetailPrint "Saving the current RRISE installation for rollback..."
    CreateDirectory "$RollbackDir"
    StrCpy $MoveSourceDir "$INSTDIR"
    StrCpy $MoveDestinationDir "$RollbackDir"
    Call MoveDirectoryContents
    ${If} $MoveContentsFailed == 1
      StrCpy $MoveSourceDir "$RollbackDir"
      StrCpy $MoveDestinationDir "$INSTDIR"
      Call MoveDirectoryContents
      RMDir "$RollbackDir"
      MessageBox MB_ICONSTOP|MB_OK "无法创建当前 RRISE 安装的回退点。请关闭所有正在使用 RRISE 文件的程序，并确认安装程序已获得管理员权限后重试。"
      Abort
    ${EndIf}
    StrCpy $HadExistingInstall 1
  ${EndIf}

  StrCpy $RollbackPrepared 1
  DetailPrint "Installation rollback point created."
FunctionEnd

Function RollbackInstallation
  ; Restore in reverse dependency order. DebugServerConsole is stopped first
  ; so locked debugger files cannot block restoration of the old payload.
  ${If} $RollbackPrepared != 1
    Return
  ${EndIf}
  ${If} $InstallCommitted == 1
    Return
  ${EndIf}

  StrCpy $RollbackPerformed 1
  StrCpy $RollbackFailed 0
  DetailPrint "Rolling back the incomplete RRISE installation..."
  Call KillDebugServerConsole

  Delete "$DESKTOP\RRISE.lnk"
  ${If} $HadDesktopShortcut == 1
    CopyFiles /SILENT "$PLUGINSDIR\previous-desktop.lnk" "$DESKTOP\RRISE.lnk"
    ${IfNot} ${FileExists} "$DESKTOP\RRISE.lnk"
      StrCpy $RollbackFailed 1
    ${EndIf}
  ${EndIf}

  Delete "$SMPROGRAMS\RRISE\RRISE.lnk"
  ${If} $HadStartMenuShortcut == 1
    CreateDirectory "$SMPROGRAMS\RRISE"
    CopyFiles /SILENT "$PLUGINSDIR\previous-start-menu.lnk" "$SMPROGRAMS\RRISE\RRISE.lnk"
    ${IfNot} ${FileExists} "$SMPROGRAMS\RRISE\RRISE.lnk"
      StrCpy $RollbackFailed 1
    ${EndIf}
  ${Else}
    RMDir "$SMPROGRAMS\RRISE"
  ${EndIf}

  Delete "$LOCALAPPDATA\kdevappwizard\template_descriptions\riscv_layout.kdevtemplate"
  Delete "$LOCALAPPDATA\kdevappwizard\template_descriptions\riscv_ifft_layout.kdevtemplate"
  ${If} $HadCurrentTemplate == 1
    CreateDirectory "$LOCALAPPDATA\kdevappwizard\template_descriptions"
    CopyFiles /SILENT "$PLUGINSDIR\previous-riscv-layout.kdevtemplate" "$LOCALAPPDATA\kdevappwizard\template_descriptions\riscv_layout.kdevtemplate"
    ${IfNot} ${FileExists} "$LOCALAPPDATA\kdevappwizard\template_descriptions\riscv_layout.kdevtemplate"
      StrCpy $RollbackFailed 1
    ${EndIf}
  ${EndIf}
  ${If} $HadLegacyTemplate == 1
    CreateDirectory "$LOCALAPPDATA\kdevappwizard\template_descriptions"
    CopyFiles /SILENT "$PLUGINSDIR\previous-riscv-ifft-layout.kdevtemplate" "$LOCALAPPDATA\kdevappwizard\template_descriptions\riscv_ifft_layout.kdevtemplate"
    ${IfNot} ${FileExists} "$LOCALAPPDATA\kdevappwizard\template_descriptions\riscv_ifft_layout.kdevtemplate"
      StrCpy $RollbackFailed 1
    ${EndIf}
  ${EndIf}

  DeleteRegKey HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\RRISE"
  DeleteRegKey HKLM "Software\KDE e.V.\RRISE"
  ${If} $HadInstallRegistry == 1
    WriteRegStr HKLM "Software\KDE e.V.\RRISE" "Install_Dir" "$PreviousInstallDir"
  ${EndIf}
  ${If} $HadUninstallRegistry == 1
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\RRISE" "DisplayName" "$PreviousDisplayName"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\RRISE" "DisplayIcon" "$PreviousDisplayIcon"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\RRISE" "Publisher" "$PreviousPublisher"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\RRISE" "UninstallString" "$PreviousUninstallString"
  ${EndIf}

  SetOutPath "$TEMP"
  RMDir /r "$INSTDIR"
  ${If} $HadExistingInstall == 1
    CreateDirectory "$INSTDIR"
    StrCpy $MoveSourceDir "$RollbackDir"
    StrCpy $MoveDestinationDir "$INSTDIR"
    Call MoveDirectoryContents
    ${If} $MoveContentsFailed == 1
      StrCpy $RollbackFailed 1
    ${Else}
      RMDir "$RollbackDir"
    ${EndIf}
  ${Else}
    Call CheckDirectoryHasEntries
    ${If} $DirectoryHasEntries == 1
      StrCpy $RollbackFailed 1
    ${EndIf}
  ${EndIf}

  ${If} $RollbackFailed == 0
    StrCpy $RollbackPrepared 0
    DetailPrint "Installation rollback completed."
  ${Else}
    DetailPrint "Installation rollback failed. Preserved backup: $RollbackDir"
  ${EndIf}
FunctionEnd

Function HandleInstallAbort
  StrCpy $RollbackPerformed 0
  Call RollbackInstallation
  ${If} $RollbackPerformed == 1
    ${If} $RollbackFailed == 0
      MessageBox MB_ICONINFORMATION|MB_OK "安装已取消，安装前的 RRISE 状态已经恢复。"
    ${Else}
      MessageBox MB_ICONSTOP|MB_OK "安装已取消，但自动回退未能完成。原安装备份保留在：$RollbackDir"
    ${EndIf}
  ${EndIf}
FunctionEnd

Function .onInstFailed
  StrCpy $RollbackPerformed 0
  Call RollbackInstallation
  ${If} $RollbackPerformed == 1
    ${If} $RollbackFailed == 0
      MessageBox MB_ICONEXCLAMATION|MB_OK "安装失败，安装前的 RRISE 状态已经恢复。"
    ${Else}
      MessageBox MB_ICONSTOP|MB_OK "安装失败且自动回退未能完成。原安装备份保留在：$RollbackDir"
    ${EndIf}
  ${EndIf}
FunctionEnd

Function .onInstSuccess
  StrCpy $InstallCommitted 1
  ${If} $RollbackPrepared == 1
    DetailPrint "Removing the completed installation rollback point..."
    RMDir /r "$RollbackDir"
    ${If} ${FileExists} "$RollbackDir\*.*"
      MessageBox MB_ICONEXCLAMATION|MB_OK "RRISE 已安装成功，但旧版本备份未能自动删除：$RollbackDir。确认新版本正常后可手动删除该目录。"
    ${EndIf}
    StrCpy $RollbackPrepared 0
  ${EndIf}
FunctionEnd

Function un.KillDebugServerConsole
  DetailPrint "Stopping DebugServerConsole.exe if it is running..."
  nsExec::ExecToLog '"$SYSDIR\taskkill.exe" /F /IM DebugServerConsole.exe /T'
FunctionEnd

Function WriteCkLinkLog
  Exch $0
  ${If} $CkLinkLogHandle != ""
    FileWriteUTF16LE $CkLinkLogHandle "$0$\r$\n"
  ${EndIf}
  Pop $0
FunctionEnd

Function OpenCkLinkLog
  StrCpy $CkLinkLogHandle ""
  ReadEnvStr $0 "ProgramData"
  ${If} $0 == ""
    ReadEnvStr $0 "ALLUSERSPROFILE"
  ${EndIf}

  ${If} $0 != ""
    StrCpy $1 "$0\RRISE\logs"
    CreateDirectory "$1"
    StrCpy $CkLinkLogPath "$1\cklink-driver-install.log"
  ${Else}
    StrCpy $CkLinkLogPath "$TEMP\RRISE-cklink-driver-install.log"
  ${EndIf}

  ClearErrors
  FileOpen $CkLinkLogHandle "$CkLinkLogPath" w
  ${If} ${Errors}
    StrCpy $CkLinkLogHandle ""
    StrCpy $CkLinkLogPath "$TEMP\RRISE-cklink-driver-install.log"
    ClearErrors
    FileOpen $CkLinkLogHandle "$CkLinkLogPath" w
  ${EndIf}

  ${If} ${Errors}
    StrCpy $CkLinkLogHandle ""
    DetailPrint "Unable to create CK-Link driver installation log."
  ${Else}
    FileWriteUTF16LE /BOM $CkLinkLogHandle "RRISE CK-Link driver installation log$\r$\n"
  ${EndIf}
FunctionEnd

Function InstallOneCkLinkDriver
  ${IfNot} ${FileExists} "$CkLinkInfPath"
    DetailPrint "Missing CK-Link driver package: $CkLinkInfPath"
    Push "MISSING: $CkLinkInfPath"
    Call WriteCkLinkLog
    IntOp $CkLinkDriverFailures $CkLinkDriverFailures + 1
    Return
  ${EndIf}

  DetailPrint "Installing CK-Link driver package: $CkLinkInfPath"
  Push "INF: $CkLinkInfPath"
  Call WriteCkLinkLog

  ${If} $CkLinkUseModernPnPUtil == 1
    Push "Command mode: pnputil /add-driver /install"
    Call WriteCkLinkLog
    nsExec::ExecToStack /OEM '"$SYSDIR\pnputil.exe" /add-driver "$CkLinkInfPath" /install'
  ${Else}
    ; Win7 returns ERROR_NO_MORE_ITEMS when -i cannot bind an INF to a
    ; currently connected device. The bundled INFs cover different CK-Link
    ; generations, so import every package and let Plug and Play select the
    ; matching package when the device is connected.
    Push "Command mode: pnputil -a (stage only; device binding is deferred to Plug and Play)"
    Call WriteCkLinkLog
    nsExec::ExecToStack /OEM '"$SYSDIR\pnputil.exe" -a "$CkLinkInfPath"'
  ${EndIf}
  Pop $0
  Pop $1

  DetailPrint "$1"
  Push "Exit code: $0"
  Call WriteCkLinkLog
  Push "$1"
  Call WriteCkLinkLog

  ${If} $0 == 0
    IntOp $CkLinkDriverSuccesses $CkLinkDriverSuccesses + 1
  ${ElseIf} $0 == 259
    ; ERROR_NO_MORE_ITEMS means the INF was accepted but no connected device
    ; needed a new binding. PnPUtil may return this when the installed driver
    ; is already current or when the matching device is not connected.
    IntOp $CkLinkDriverDeferred $CkLinkDriverDeferred + 1
  ${ElseIf} $0 == 3010
    IntOp $CkLinkDriverSuccesses $CkLinkDriverSuccesses + 1
    StrCpy $CkLinkRebootRequired 1
    SetRebootFlag true
  ${Else}
    IntOp $CkLinkDriverFailures $CkLinkDriverFailures + 1
  ${EndIf}
FunctionEnd

Function InstallCkLinkDrivers
  StrCpy $CkLinkDriverRoot "$INSTDIR\${CKLINK_DRIVER_ROOT}"
  ${IfNot} ${FileExists} "$CkLinkDriverRoot\csky-cklink.inf"
    MessageBox MB_ICONEXCLAMATION|MB_OK "未找到 CK-Link 调试驱动文件。调试功能可能无法识别板卡。"
    Return
  ${EndIf}

  Call OpenCkLinkLog
  StrCpy $CkLinkDriverSuccesses 0
  StrCpy $CkLinkDriverDeferred 0
  StrCpy $CkLinkDriverFailures 0
  StrCpy $CkLinkRebootRequired 0

  ReadRegStr $0 HKLM "SOFTWARE\Microsoft\Windows NT\CurrentVersion" "ProductName"
  ReadRegStr $1 HKLM "SOFTWARE\Microsoft\Windows NT\CurrentVersion" "CurrentBuildNumber"
  Push "OS: $0 (build $1)"
  Call WriteCkLinkLog

  ${If} ${IsWin7}
    Push "SKIPPED: automatic CK-Link driver installation is disabled on Windows 7."
    Call WriteCkLinkLog
    Push "The driver payload remains available under: $CkLinkDriverRoot"
    Call WriteCkLinkLog
    ${If} $CkLinkLogHandle != ""
      FileClose $CkLinkLogHandle
      StrCpy $CkLinkLogHandle ""
    ${EndIf}
    DetailPrint "Skipping automatic CK-Link driver installation on Windows 7."
    MessageBox MB_ICONINFORMATION|MB_OK "为避免旧版 CK-Link 内核驱动影响 Windows 7 系统稳定性，安装程序不会自动安装调试驱动。$\r$\n$\r$\n驱动文件已保留在：$CkLinkDriverRoot$\r$\n请先确认 RRISE 可以正常启动，再根据 CK-Link 硬件型号手动安装对应驱动。"
    Return
  ${EndIf}

  ; Modern PnPUtil syntax was introduced by Windows 10 1607 (build 14393).
  ${If} ${AtLeastBuild} 14393
    StrCpy $CkLinkUseModernPnPUtil 1
    DetailPrint "Installing CK-Link debug drivers with Windows 10+ PnPUtil syntax..."
  ${Else}
    StrCpy $CkLinkUseModernPnPUtil 0
    DetailPrint "Staging CK-Link debug drivers with legacy Windows PnPUtil syntax..."
  ${EndIf}

  ${If} ${RunningX64}
    ${DisableX64FSRedirection}
  ${EndIf}

  ; Stage both legacy VID_C510 and current VID_32BF CK-Link driver families.
  StrCpy $CkLinkInfPath "$CkLinkDriverRoot\csky-cklink.inf"
  Call InstallOneCkLinkDriver
  StrCpy $CkLinkInfPath "$CkLinkDriverRoot\libusbk\csky-cklink-v2.inf"
  Call InstallOneCkLinkDriver
  StrCpy $CkLinkInfPath "$CkLinkDriverRoot\winusb\csky-cklink-winusb.inf"
  Call InstallOneCkLinkDriver
  StrCpy $CkLinkInfPath "$CkLinkDriverRoot\cdc\csky-cklink-serial-port.inf"
  Call InstallOneCkLinkDriver

  ${If} ${RunningX64}
    ${EnableX64FSRedirection}
  ${EndIf}

  Push "Summary: success=$CkLinkDriverSuccesses, deferred=$CkLinkDriverDeferred, failed=$CkLinkDriverFailures, reboot=$CkLinkRebootRequired"
  Call WriteCkLinkLog
  ${If} $CkLinkUseModernPnPUtil == 0
    Push "Legacy Windows note: reconnect CK-Link after setup so Plug and Play can bind the matching staged package."
    Call WriteCkLinkLog
  ${EndIf}
  ${If} $CkLinkLogHandle != ""
    FileClose $CkLinkLogHandle
    StrCpy $CkLinkLogHandle ""
  ${EndIf}

  ${If} $CkLinkDriverFailures != 0
    MessageBox MB_ICONEXCLAMATION|MB_OK "CK-Link 调试驱动包未全部导入成功：成功 $CkLinkDriverSuccesses 项，失败 $CkLinkDriverFailures 项。$\r$\n$\r$\nWindows 7 请确认已安装 SP1 和 SHA-2 代码签名支持更新。详细信息：$CkLinkLogPath"
  ${Else}
    ${If} $CkLinkDriverDeferred != 0
      DetailPrint "CK-Link driver packages imported; $CkLinkDriverDeferred device binding(s) were already current or deferred. Log: $CkLinkLogPath"
    ${Else}
      DetailPrint "CK-Link driver packages staged successfully. Log: $CkLinkLogPath"
    ${EndIf}
  ${EndIf}
FunctionEnd

Function un.CheckRRISEClosed
  nsExec::ExecToStack '"$SYSDIR\cmd.exe" /C tasklist /FI "IMAGENAME eq KDevelop.exe" /NH | findstr /I /C:"KDevelop.exe" >NUL'
  Pop $0
  Pop $1
  ${If} $0 == 0
    MessageBox MB_ICONEXCLAMATION|MB_OK "RRISE 正在运行。请先关闭 RRISE 后再卸载。"
    Abort
  ${EndIf}
FunctionEnd

Function .onInit
  StrCpy $RollbackPrepared 0
  StrCpy $InstallCommitted 0
  ${If} ${IsWin7}
    MessageBox MB_ICONEXCLAMATION|MB_YESNO|MB_DEFBUTTON2 "Windows 7 安全提示：安装前必须先拔下 CK-Link 调试器并重启系统。旧版 RRISE 安装过的 libusb0/libusbK 驱动不会随主程序卸载，连接设备时可能导致系统卡死。$\r$\n$\r$\n请仅在已经拔下 CK-Link 并完成重启后继续。是否确认继续安装？" IDYES win7_install_confirmed
    Abort
    win7_install_confirmed:
  ${EndIf}
FunctionEnd

Function un.onInit
  Call un.CheckRRISEClosed
FunctionEnd

Section "RRISE 主程序" SEC_APP
  SectionIn RO

  Call CheckRRISEClosed
  Call KillDebugServerConsole
  Call PrepareInstallRollback
  Delete "$INSTDIR\pics\logo.png"
  Delete "$INSTDIR\pics\logo.ico"
  Delete "$INSTDIR\lib\plugins\kdevplatform\66\kdevcraft.dll"
  Delete "$INSTDIR\bin\data\kdevappwizard\templates\riscv_ifft_layout.tar.bz2"
  Delete "$LOCALAPPDATA\kdevappwizard\template_descriptions\riscv_ifft_layout.kdevtemplate"
  SetOutPath "$INSTDIR"
  File /r "${APP_SOURCE}\app\*.*"
  SetOutPath "$INSTDIR\licenses"
  File /r "${APP_SOURCE}\licenses\*.*"
  SetOutPath "$INSTDIR"
  Call InstallCkLinkDrivers

  CreateDirectory "$LOCALAPPDATA\kdevappwizard\template_descriptions"
  CopyFiles /SILENT "$INSTDIR\bin\data\kdevappwizard\template_descriptions\riscv_layout.kdevtemplate" "$LOCALAPPDATA\kdevappwizard\template_descriptions\riscv_layout.kdevtemplate"

  CreateDirectory "$SMPROGRAMS\RRISE"
  CreateShortcut "$SMPROGRAMS\RRISE\RRISE.lnk" "$INSTDIR\KDevelop.exe" "" "$INSTDIR\pics\rrise-logo.ico" 0
  CreateShortcut "$DESKTOP\RRISE.lnk" "$INSTDIR\KDevelop.exe" "" "$INSTDIR\pics\rrise-logo.ico" 0

  WriteRegStr HKLM "Software\KDE e.V.\RRISE" "Install_Dir" "$INSTDIR"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\RRISE" "DisplayName" "RRISE"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\RRISE" "DisplayIcon" "$INSTDIR\pics\rrise-logo.ico"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\RRISE" "Publisher" "KDE e.V."
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\RRISE" "UninstallString" "$INSTDIR\Uninstall.exe"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
SectionEnd

Section /o "CP210x USB-to-UART driver" SEC_CP210X
  SetOutPath "$INSTDIR\drivers\CP210x"
  File /r "${APP_SOURCE}\drivers\CP210x\*.*"

  ${If} ${RunningX64}
    ExecWait '"$INSTDIR\drivers\CP210x\CP210xVCPInstaller_x64.exe"'
  ${Else}
    ExecWait '"$INSTDIR\drivers\CP210x\CP210xVCPInstaller_x86.exe"'
  ${EndIf}
SectionEnd

Section "Uninstall"
  Call un.KillDebugServerConsole

  Delete "$DESKTOP\RRISE.lnk"
  Delete "$SMPROGRAMS\RRISE\RRISE.lnk"
  RMDir "$SMPROGRAMS\RRISE"

  DeleteRegKey HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\RRISE"
  DeleteRegKey HKLM "Software\KDE e.V.\RRISE"

  Delete "$INSTDIR\Uninstall.exe"
  RMDir /r "$INSTDIR"
SectionEnd
