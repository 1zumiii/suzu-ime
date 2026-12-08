; Suzu 输入法安装程序（NSIS）。参照小狼毫 output/install.nsi：NSIS 负责界面、解压、提权，
; 安装生命周期里的其余步骤交给 SuzuSetup.exe（停服务、迁移旧 MSI 版、替换被占用的 TIP、
; 加入输入法列表），见 windows/SuzuSetup/src/main.cpp。
;
; 编译：makensis /DVERSION=0.1.29 /DSTAGE=<stage 目录> /DOUTFILE=<输出路径> windows\Installer\suzu.nsi
;
; 约定：
; - 整个安装只有一个进度条。旧 MSI 版在后台静默卸载，不出第二个窗口。
; - 不关闭任何其他程序，不重启电脑。被占用的 TIP 改名后在下次重启时删除，不提示重启。
; - 不碰用户数据（%APPDATA%、%LOCALAPPDATA% 下的词库、模型、设置），卸载也保留。

Unicode true
SetCompressor /SOLID lzma
SetCompressorDictSize 64
RequestExecutionLevel admin
ManifestDPIAware true

!ifndef VERSION
  !error "需要 /DVERSION=x.y.z"
!endif
!ifndef STAGE
  !error "需要 /DSTAGE=<stage 目录>"
!endif
!ifndef OUTFILE
  !define OUTFILE "SuzuSetup-${VERSION}-x64.exe"
!endif

!define PRODUCT "Suzu 输入法"
!define UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\Suzu"
!define RUN_KEY "Software\Microsoft\Windows\CurrentVersion\Run"

!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "x64.nsh"
!include "WinVer.nsh"
!include "FileFunc.nsh"

Name "${PRODUCT}"
OutFile "${OUTFILE}"
InstallDir "$PROGRAMFILES64\Suzu"
BrandingText "Suzu ${VERSION}"
ShowInstDetails nevershow
ShowUninstDetails nevershow

VIProductVersion "${VERSION}.0"
VIAddVersionKey /LANG=2052 "ProductName" "${PRODUCT}"
VIAddVersionKey /LANG=2052 "ProductVersion" "${VERSION}"
VIAddVersionKey /LANG=2052 "FileVersion" "${VERSION}"
VIAddVersionKey /LANG=2052 "FileDescription" "${PRODUCT} 安装程序"
VIAddVersionKey /LANG=2052 "CompanyName" "Suzu"
VIAddVersionKey /LANG=2052 "LegalCopyright" "Suzu"

!define MUI_ICON "..\assets\suzu.ico"
!define MUI_UNICON "..\assets\suzu.ico"
!define MUI_ABORTWARNING
; 有文件要重启后才删时也不提示重启
!define MUI_FINISHPAGE_NOREBOOTSUPPORT
!define MUI_UNFINISHPAGE_NOREBOOTSUPPORT

!define MUI_FINISHPAGE_TITLE "${PRODUCT} 已安装"
!define MUI_FINISHPAGE_TEXT "按 Win + 空格 即可切换到 Suzu。首次使用请在设置的“模型”页下载语言模型。"
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "打开 Suzu 设置"
!define MUI_FINISHPAGE_RUN_FUNCTION LaunchSettings

!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_UNPAGE_FINISH
!insertmacro MUI_LANGUAGE "SimpChinese"

; 安装程序是提权的。经 explorer.exe 启动，程序拿到的是当前用户的普通令牌。
Function LaunchSettings
  Exec '"$WINDIR\explorer.exe" "$INSTDIR\settings\SuzuSettings.exe"'
FunctionEnd

; SuzuSetup.exe 的一步。失败时说明并中止，日志在 %TEMP%\SuzuSetup.log。
!macro SetupStep ARGS FAILTEXT
  ExecWait '"$PLUGINSDIR\SuzuSetup.exe" ${ARGS}' $0
  ${If} $0 != 0
    MessageBox MB_ICONSTOP "${FAILTEXT}$\r$\n$\r$\n错误代码 $0，详细信息见 $TEMP\SuzuSetup.log。"
    Abort
  ${EndIf}
!macroend

Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "${PRODUCT} 只支持 64 位 Windows。"
    Abort
  ${EndIf}
  ${IfNot} ${AtLeastWin10}
    MessageBox MB_ICONSTOP "${PRODUCT} 需要 Windows 10 或更高版本。"
    Abort
  ${EndIf}
  SetRegView 64
FunctionEnd

Section "Install"
  SetRegView 64
  SetShellVarContext all
  InitPluginsDir
  SetOutPath "$PLUGINSDIR"
  File "${STAGE}\SuzuSetup.exe"

  DetailPrint "正在停止 Suzu 服务…"
  !insertmacro SetupStep 'stop "$INSTDIR"' "无法停止正在运行的 Suzu 服务。"
  DetailPrint "正在清理旧版本…"
  !insertmacro SetupStep 'migrate "$INSTDIR"' "无法卸载旧版 Suzu（MSI 安装包）。"

  DetailPrint "正在安装文件…"
  SetDetailsPrint none
  SetOverwrite on
  ; 整个替换这两个目录：新版删掉的文件不会残留
  RMDir /r "$INSTDIR\settings"
  RMDir /r "$INSTDIR\share"
  SetOutPath "$INSTDIR"
  File "${STAGE}\*.exe"
  File "${STAGE}\*.dll"
  SetOutPath "$INSTDIR\settings"
  File /r "${STAGE}\settings\*"
  SetOutPath "$INSTDIR\share"
  File /r "${STAGE}\share\*"
  ; TIP 只放副本，宿主实际加载的 tip\<arch>\SuzuTIP.dll 由 SuzuSetup 替换（可能正被占用）
  SetOutPath "$INSTDIR\payload\x64"
  File "${STAGE}\x64\SuzuTIP.dll"
  SetOutPath "$INSTDIR\payload\x86"
  File "${STAGE}\x86\SuzuTIP.dll"
  SetOutPath "$INSTDIR"
  SetDetailsPrint both

  DetailPrint "正在注册输入法…"
  !insertmacro SetupStep 'install "$INSTDIR"' "无法注册 Suzu 输入法。"

  WriteRegStr HKLM "${RUN_KEY}" "SuzuServer" '"$INSTDIR\SuzuServer.exe"'
  CreateDirectory "$SMPROGRAMS\Suzu"
  CreateShortcut "$SMPROGRAMS\Suzu\Suzu 输入法设置.lnk" "$INSTDIR\settings\SuzuSettings.exe" "" "$INSTDIR\settings\SuzuSettings.exe" 0 SW_SHOWNORMAL "" "打开 Suzu 输入法外观、本地 AI 与词库迁移设置"

  WriteUninstaller "$INSTDIR\uninstall.exe"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayName" "${PRODUCT}"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${UNINST_KEY}" "Publisher" "Suzu"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayIcon" '"$INSTDIR\SuzuServer.exe"'
  WriteRegStr HKLM "${UNINST_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${UNINST_KEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKLM "${UNINST_KEY}" "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
  WriteRegStr HKLM "${UNINST_KEY}" "URLInfoAbout" "https://github.com/1zumiii/suzu-ime"
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $1 $2 $3
  IntFmt $1 "0x%08X" $1
  WriteRegDWORD HKLM "${UNINST_KEY}" "EstimatedSize" $1

  DetailPrint "正在启动 Suzu…"
  !insertmacro SetupStep 'finish' "无法完成安装。"
  Exec '"$WINDIR\explorer.exe" "$INSTDIR\SuzuServer.exe"'
  SetRebootFlag false
SectionEnd

Section "Uninstall"
  SetRegView 64
  SetShellVarContext all
  ; 卸载程序运行在临时副本里，安装目录里的 SuzuSetup.exe 不会被占用
  ExecWait '"$INSTDIR\SuzuSetup.exe" uninstall "$INSTDIR"'
  DeleteRegValue HKLM "${RUN_KEY}" "SuzuServer"
  Delete "$SMPROGRAMS\Suzu\Suzu 输入法设置.lnk"
  RMDir "$SMPROGRAMS\Suzu"
  ; 宿主还加载着的 TIP 已被改名并登记重启后删除，这里删得掉的先删
  RMDir /r /REBOOTOK "$INSTDIR"
  DeleteRegKey HKLM "${UNINST_KEY}"
  SetRebootFlag false
SectionEnd
