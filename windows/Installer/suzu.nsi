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
; - 模型可在安装前勾选，装完后由设置程序（SuzuSettings.exe --installer-downloads）以普通用户身份
;   无窗口下载，复用设置里的下载器。下载进度只以文字显示在进度条下方，进度条只管安装步骤。
;   下载失败可以重试或跳过，不影响安装结果。已有的模型不再列出下载。

Unicode true
!ifdef DEV
  SetCompress off  ; 本机试装用，见 build_installer.ps1 -Dev
!else
  SetCompressor /SOLID lzma
  SetCompressorDictSize 64
!endif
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
; 旧版局域网同步的入站防火墙规则名，升级和卸载时删掉
!define FW_RULE "Suzu Device Sync"

!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "x64.nsh"
!include "WinVer.nsh"
!include "FileFunc.nsh"
!include "WordFunc.nsh"
!include "nsDialogs.nsh"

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
!define MUI_FINISHPAGE_TEXT "按 Win + 空格 即可切换到 Suzu。没有下载的模型可以在 Suzu 设置的“模型”页下载。"
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "打开 Suzu 设置"
!define MUI_FINISHPAGE_RUN_FUNCTION LaunchSettings

Page custom ModelsPage ModelsPageLeave
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_UNPAGE_FINISH
!insertmacro MUI_LANGUAGE "SimpChinese"

; 安装程序是提权的。经 explorer.exe 启动，程序拿到的是当前用户的普通令牌。
Var ExistingInstall
Function LaunchSettings
  ${If} $ExistingInstall == 0
    ExecWait '"$PLUGINSDIR\SuzuSetup.exe" run-as-user "$INSTDIR\settings\SuzuSettings.exe" --page guide' $0
    ${If} $0 == 0
      Return
    ${EndIf}
  ${EndIf}
  Exec '"$WINDIR\explorer.exe" "$INSTDIR\settings\SuzuSettings.exe"'
FunctionEnd

; 安装时可选下载的模型。大小与 share\models.json、ModelDownloadService.GrammarKnownSize 一致。
!define AI_MODEL_ID "PG100"
!define AI_MODEL_TEXT "AI 排序模型 Suzu-UER12-PG100（约 94 MB，推荐）"
!define GRAMMAR_TEXT "语法模型 万象 LTS（约 380 MB）"
!define DOWNLOAD_PROGRESS "$TEMP\SuzuSetup-download.txt"

Var HaveModel      ; 1 = 用户目录里已经有 AI 模型
Var HaveGrammar    ; 1 = 用户目录里已经有语法模型
Var WantModel      ; 1 = 装完下载 AI 模型
Var WantGrammar    ; 1 = 装完下载语法模型
Var ModelBox
Var GrammarBox
Var DownloadLabel  ; 进度条下方显示下载进度的文字
Var DownloadArgs   ; 传给下载程序的参数

Function ModelsPage
  ${If} $HaveModel == 1
  ${AndIf} $HaveGrammar == 1
    Abort   ; 都有了，不显示这一页
  ${EndIf}
  !insertmacro MUI_HEADER_TEXT "下载模型" "选择安装完成后要下载的模型"
  nsDialogs::Create 1018
  Pop $0
  ${If} $0 == error
    Abort
  ${EndIf}
  ${NSD_CreateLabel} 0 0 100% 28u "Suzu 用本地模型给候选排序，用语法模型改进整句输入。勾选的模型会在安装完成后下载，下载失败不影响安装。"
  Pop $0
  ${NSD_CreateCheckbox} 0 34u 100% 12u "${AI_MODEL_TEXT}"
  Pop $ModelBox
  ${NSD_Check} $ModelBox
  ${If} $HaveModel == 1
    ${NSD_SetText} $ModelBox "${AI_MODEL_TEXT}（已安装）"
    EnableWindow $ModelBox 0
  ${EndIf}
  ${NSD_CreateCheckbox} 0 50u 100% 12u "${GRAMMAR_TEXT}"
  Pop $GrammarBox
  ${NSD_Check} $GrammarBox
  ${If} $HaveGrammar == 1
    ${NSD_SetText} $GrammarBox "${GRAMMAR_TEXT}（已安装）"
    EnableWindow $GrammarBox 0
  ${EndIf}
  ${NSD_CreateLabel} 0 72u 100% 24u "不勾选的模型可以以后在 Suzu 设置的“模型”页下载。"
  Pop $0
  GetDlgItem $0 $HWNDPARENT 1
  SendMessage $0 ${WM_SETTEXT} 0 "STR:安装(&I)"
  nsDialogs::Show
FunctionEnd

Function ModelsPageLeave
  StrCpy $WantModel 0
  StrCpy $WantGrammar 0
  ${If} $HaveModel != 1
    ${NSD_GetState} $ModelBox $0
    ${If} $0 == ${BST_CHECKED}
      StrCpy $WantModel 1
    ${EndIf}
  ${EndIf}
  ${If} $HaveGrammar != 1
    ${NSD_GetState} $GrammarBox $0
    ${If} $0 == ${BST_CHECKED}
      StrCpy $WantGrammar 1
    ${EndIf}
  ${EndIf}
FunctionEnd

; 在安装页进度条正下方放一行文字，下载进度只写在这里，不动进度条
Function CreateDownloadLabel
  FindWindow $R0 "#32770" "" $HWNDPARENT
  GetDlgItem $R1 $R0 1004   ; 进度条
  GetDlgItem $R2 $R0 1006   ; 进度条上方的状态文字，借它的高度和字体
  System::Call "*(i,i,i,i)p.R3"
  System::Call "user32::GetWindowRect(p R1, p R3)"
  System::Call "user32::MapWindowPoints(p 0, p R0, p R3, i 2)"
  System::Call "*$R3(i.R4, i.R5, i.R6, i.R7)"
  System::Call "user32::GetWindowRect(p R2, p R3)"
  System::Call "*$R3(i, i.R8, i, i.R9)"
  System::Free $R3
  IntOp $R9 $R9 - $R8       ; 文字高度
  IntOp $R6 $R6 - $R4       ; 宽度与进度条相同
  IntOp $R5 $R7 + 6         ; 紧贴进度条下方
  System::Call "user32::CreateWindowExW(i 0, w 'STATIC', w '', i ${WS_CHILD}|${WS_VISIBLE}, i R4, i R5, i R6, i R9, p R0, p 0, p 0, p 0)p.s"
  Pop $DownloadLabel
  SendMessage $R2 ${WM_GETFONT} 0 0 $R1
  SendMessage $DownloadLabel ${WM_SETFONT} $R1 1
FunctionEnd

!macro ShowDownloadText TEXT
  SendMessage $DownloadLabel ${WM_SETTEXT} 0 "STR:${TEXT}"
!macroend

; 以当前用户身份启动设置程序下载勾选的模型，轮询它写的进度文件（见 InstallerDownloads.cs）。
; 进度文件两分钟没有变化视为下载程序没有响应。
Function DownloadModels
  ${If} $WantModel != 1
  ${AndIf} $WantGrammar != 1
    Return
  ${EndIf}
  StrCpy $DownloadArgs ""
  ${If} $WantModel == 1
    StrCpy $DownloadArgs "--model ${AI_MODEL_ID}"
  ${EndIf}
  ${If} $WantGrammar == 1
    StrCpy $DownloadArgs "$DownloadArgs --grammar"
  ${EndIf}
  DetailPrint "正在下载模型…"
  Call CreateDownloadLabel

  retry:
  Delete "${DOWNLOAD_PROGRESS}"
  !insertmacro ShowDownloadText "正在启动下载…"
  ExecWait '"$PLUGINSDIR\SuzuSetup.exe" run-as-user "$INSTDIR\settings\SuzuSettings.exe" --installer-downloads $DownloadArgs --progress-file "${DOWNLOAD_PROGRESS}"' $0
  ${If} $0 != 0
    StrCpy $R7 "无法启动下载程序（错误代码 $0）"
    Goto failed
  ${EndIf}
  StrCpy $R5 ""   ; 上次读到的内容
  StrCpy $R6 0    ; 连续多少次没有变化
  poll:
    Sleep 250
    StrCpy $2 ""
    ClearErrors
    FileOpen $1 "${DOWNLOAD_PROGRESS}" r
    ${IfNot} ${Errors}
      FileReadUTF16LE $1 $2
      FileClose $1
    ${EndIf}
    ${If} $2 == $R5
      IntOp $R6 $R6 + 1
      ${If} $R6 > 480
        StrCpy $R7 "下载程序两分钟没有响应"
        Goto failed
      ${EndIf}
      Goto poll
    ${EndIf}
    StrCpy $R5 $2
    StrCpy $R6 0
    StrCpy $3 $2 4
    StrCpy $4 $2 6
    ${If} $3 == "run|"
      ${WordFind} "$2" "|" "-1" $4
      !insertmacro ShowDownloadText "$4"
    ${ElseIf} $3 == "done"
      !insertmacro ShowDownloadText "模型已下载"
      Delete "${DOWNLOAD_PROGRESS}"
      Return
    ${ElseIf} $4 == "error|"
      StrCpy $R7 $2 "" 6
      Goto failed
    ${EndIf}
    Goto poll

  failed:
  !insertmacro ShowDownloadText "模型下载失败：$R7"
  MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "模型下载失败：$R7$\r$\n$\r$\nSuzu 已经装好。点“重试”再下载一次；点“取消”跳过，以后可以在 Suzu 设置的“模型”页下载。" /SD IDCANCEL IDRETRY retry
  !insertmacro ShowDownloadText "已跳过模型下载，可以以后在 Suzu 设置的“模型”页下载。"
  Delete "${DOWNLOAD_PROGRESS}"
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
  StrCpy $ExistingInstall 0
  ReadRegStr $0 HKLM "${UNINST_KEY}" "InstallLocation"
  ${If} ${FileExists} "$INSTDIR\SuzuServer.exe"
  ${OrIf} ${FileExists} "$0\SuzuServer.exe"
    StrCpy $ExistingInstall 1
  ${EndIf}
  ; 用户目录里已有的模型不再列出（升级时通常都有，直接跳过模型页）
  StrCpy $HaveModel 0
  StrCpy $HaveGrammar 0
  ${If} ${FileExists} "$LOCALAPPDATA\Suzu\models\*.gguf"
    StrCpy $HaveModel 1
  ${EndIf}
  ${If} ${FileExists} "$LOCALAPPDATA\Suzu\rime\wanxiang-lts-zh-hans.gram"
    StrCpy $HaveGrammar 1
  ${EndIf}
  ; 静默安装不下载模型
  StrCpy $WantModel 0
  StrCpy $WantGrammar 0
FunctionEnd

Section "Install"
  SetRegView 64
  SetShellVarContext all
  InitPluginsDir
  SetOutPath "$PLUGINSDIR"
  File "${STAGE}\SuzuSetup.exe"

  ; 旧服务照常打字：先把新文件解压到 next，建好词库索引，最后停一下服务、改名换上
  ExecWait '"$PLUGINSDIR\SuzuSetup.exe" clean "$INSTDIR"'
  DetailPrint "正在解压文件…"
  SetDetailsPrint none
  SetOverwrite on
  SetOutPath "$INSTDIR\next"
  File "${STAGE}\*.exe"
  File "${STAGE}\*.dll"
  SetOutPath "$INSTDIR\next\settings"
  File /r "${STAGE}\settings\*"
  SetOutPath "$INSTDIR\next\share"
  File /r "${STAGE}\share\*"
  ; TIP 只放副本，宿主实际加载的 tip\<arch>\SuzuTIP.dll 由 SuzuSetup 替换（可能正被占用）
  SetOutPath "$INSTDIR\next\payload\x64"
  File "${STAGE}\x64\SuzuTIP.dll"
  SetOutPath "$INSTDIR\next\payload\x86"
  File "${STAGE}\x86\SuzuTIP.dll"
  SetOutPath "$PLUGINSDIR"   ; 当前目录在 next 里时改不了名
  SetDetailsPrint both

  DetailPrint "正在准备词库…"
  ExecWait '"$PLUGINSDIR\SuzuSetup.exe" prepare "$INSTDIR"'

  DetailPrint "正在换上新版…"
  !insertmacro SetupStep 'stop "$INSTDIR"' "无法停止正在运行的 Suzu 服务。"
  !insertmacro SetupStep 'migrate "$INSTDIR"' "无法卸载旧版 Suzu（MSI 安装包）。"
  !insertmacro SetupStep 'swap "$INSTDIR"' "有文件正被占用，没有换上新版，原来的版本未改动。"
  !insertmacro SetupStep 'install "$INSTDIR"' "无法注册 Suzu 输入法。"
  !insertmacro SetupStep 'finish' "无法完成安装。"
  ExecWait '"$PLUGINSDIR\SuzuSetup.exe" start "$INSTDIR"'
  SetOutPath "$INSTDIR"

  DetailPrint "正在完成安装…"
  ExecWait '"$PLUGINSDIR\SuzuSetup.exe" clean "$INSTDIR"'
  ; 2.3 及以前随包的 librime，新引擎不用
  Delete "$INSTDIR\rime.dll"

  ; 旧版的同步走局域网，留了一条防火墙规则，现在用不到了
  nsExec::Exec 'netsh advfirewall firewall delete rule name="${FW_RULE}"'
  Pop $0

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

  Call DownloadModels
  SetRebootFlag false
SectionEnd

Section "Uninstall"
  SetRegView 64
  SetShellVarContext all
  ; 卸载程序运行在临时副本里，安装目录里的 SuzuSetup.exe 不会被占用
  ExecWait '"$INSTDIR\SuzuSetup.exe" uninstall "$INSTDIR"'
  nsExec::Exec 'netsh advfirewall firewall delete rule name="${FW_RULE}"'
  Pop $0
  DeleteRegValue HKLM "${RUN_KEY}" "SuzuServer"
  Delete "$SMPROGRAMS\Suzu\Suzu 输入法设置.lnk"
  RMDir "$SMPROGRAMS\Suzu"
  ; 宿主还加载着的 TIP 已被改名并登记重启后删除，这里删得掉的先删
  RMDir /r /REBOOTOK "$INSTDIR"
  DeleteRegKey HKLM "${UNINST_KEY}"
  SetRebootFlag false
SectionEnd
