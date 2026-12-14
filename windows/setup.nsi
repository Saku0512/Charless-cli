Unicode true
!include "MUI2.nsh"
!include "x64.nsh"
!define KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\Charless"
Name "Charless ${CHARLESS_DISPLAY}"
VIProductVersion "${CHARLESS_VERSION}"
VIAddVersionKey "ProductName" "Charless"
VIAddVersionKey "ProductVersion" "${CHARLESS_DISPLAY}"
VIAddVersionKey "FileVersion" "${CHARLESS_VERSION}"
VIAddVersionKey "FileDescription" "Charless Windows x64 Setup"
VIAddVersionKey "OriginalFilename" "Charless-Setup.exe"
VIAddVersionKey "LegalCopyright" "Copyright (c) 2025-2026 Saku0512"
OutFile "..\dist\Charless-Setup.exe"
InstallDir "$LOCALAPPDATA\Programs\Charless"
RequestExecutionLevel user
SetCompressor /SOLID lzma
!ifdef WITH_DESKTOP
!define MUI_WELCOMEPAGE_TEXT "Charless エディタと CLI（63.exe）をインストールします。$\r$\nWebView2 がない場合は Microsoft から取得します。$\r$\n$\r$\n$INSTDIR"
!else
!define MUI_WELCOMEPAGE_TEXT "Charless コンパイラ（63.exe）をこのユーザー用にインストールし、ユーザーの PATH に追加します。$\r$\n$\r$\nインストール先$\r$\n$INSTDIR"
!endif
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_TEXT "新しいコマンドプロンプトを開いて、63 hello.63 でコンパイルできます。$\r$\n$\r$\n生成した 63.out.exe は単体で実行できます。"
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "Japanese"
!insertmacro MUI_LANGUAGE "English"

Function .onInit
  ${If} ${RunningX64}
  ${Else}
    MessageBox MB_OK|MB_ICONSTOP "Windows x64 required" /SD IDOK
    Abort
  ${EndIf}
FunctionEnd

Section
!ifdef WITH_DESKTOP
  !define WEBVIEW "Software\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}"
  ReadRegStr $0 HKLM "${WEBVIEW}" "pv"
  StrCmp $0 "" user_runtime
  StrCmp $0 "0.0.0.0" user_runtime runtime_ready
  user_runtime:
  ReadRegStr $0 HKCU "${WEBVIEW}" "pv"
  StrCmp $0 "" install_runtime
  StrCmp $0 "0.0.0.0" install_runtime runtime_ready
  install_runtime:
  InitPluginsDir
  File /oname=$PLUGINSDIR\WebView2Setup.exe "..\dist\WebView2Setup.exe"
  ClearErrors
  ExecWait '"$PLUGINSDIR\WebView2Setup.exe" /silent /install' $0
  IfErrors runtime_error
  StrCmp $0 0 runtime_ready
  runtime_error:
    MessageBox MB_OK|MB_ICONSTOP "WebView2 のインストールに失敗しました。" /SD IDOK
    SetErrorLevel 1
    Abort
  runtime_ready:
!endif
  SetOutPath "$INSTDIR"
!ifdef WITH_DESKTOP
  File "..\dist\Charless.exe"
  CreateShortcut "$SMPROGRAMS\Charless.lnk" "$INSTDIR\Charless.exe"
!endif
  File "..\dist\63.exe"
  File /oname=LICENSE.txt "..\LICENSE"
  File "..\dist\fasm.exe"
  File "..\dist\FASM-LICENSE.txt"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  WriteRegStr HKCU "${KEY}" "DisplayName" "Charless (63)"
  WriteRegStr HKCU "${KEY}" "DisplayVersion" "${CHARLESS_DISPLAY}"
  WriteRegStr HKCU "${KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKCU "${KEY}" "InstallLocation" "$INSTDIR"
  WriteRegDWORD HKCU "${KEY}" "NoModify" 1
  WriteRegDWORD HKCU "${KEY}" "NoRepair" 1
  InitPluginsDir
  File /oname=$PLUGINSDIR\path.exe "..\dist\path.exe"
  ClearErrors
  ExecWait '"$PLUGINSDIR\path.exe" add "$INSTDIR"' $0
  IfErrors failed
  StrCmp $0 2 done
  StrCmp $0 0 0 failed
  WriteRegDWORD HKCU "${KEY}" "AddedPath" 1
  Goto done
  failed:
    MessageBox MB_OK|MB_ICONSTOP "PATH の更新に失敗しました。$INSTDIR を確認してください。" /SD IDOK
    SetErrorLevel 1
    Abort
  done:
SectionEnd

Section "Uninstall"
  ReadRegDWORD $0 HKCU "${KEY}" "AddedPath"
  StrCmp $0 1 0 files
  InitPluginsDir
  File /oname=$PLUGINSDIR\path.exe "..\dist\path.exe"
  ClearErrors
  ExecWait '"$PLUGINSDIR\path.exe" remove "$INSTDIR"' $0
  IfErrors failed
  StrCmp $0 0 files
  failed:
    SetErrorLevel 1
    Abort
  files:
!ifdef WITH_DESKTOP
  Delete "$SMPROGRAMS\Charless.lnk"
  Delete "$INSTDIR\Charless.exe"
!endif
  Delete "$INSTDIR\63.exe"
  Delete "$INSTDIR\LICENSE.txt"
  Delete "$INSTDIR\fasm.exe"
  Delete "$INSTDIR\FASM-LICENSE.txt"
  Delete "$INSTDIR\Uninstall.exe"
  DeleteRegKey HKCU "${KEY}"
  RMDir "$INSTDIR"
SectionEnd
