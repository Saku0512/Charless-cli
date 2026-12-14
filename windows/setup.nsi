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
!define MUI_WELCOMEPAGE_TEXT "Charless コンパイラ（63.exe）をこのユーザー用にインストールし、ユーザーの PATH に追加します。$\r$\n$\r$\nインストール先$\r$\n$INSTDIR"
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
  SetOutPath "$INSTDIR"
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
  Delete "$INSTDIR\63.exe"
  Delete "$INSTDIR\LICENSE.txt"
  Delete "$INSTDIR\fasm.exe"
  Delete "$INSTDIR\FASM-LICENSE.txt"
  Delete "$INSTDIR\Uninstall.exe"
  DeleteRegKey HKCU "${KEY}"
  RMDir "$INSTDIR"
SectionEnd
