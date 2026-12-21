Unicode true
!include "MUI2.nsh"
!include "x64.nsh"
!define KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\Charless"
!ifdef WITH_DESKTOP
!define SETUP_NAME "Charless-Setup.exe"
!else
!define SETUP_NAME "Charless-CLI-Setup.exe"
!endif
Name "Charless ${CHARLESS_DISPLAY}"
VIProductVersion "${CHARLESS_VERSION}"
VIAddVersionKey "ProductName" "Charless"
VIAddVersionKey "ProductVersion" "${CHARLESS_DISPLAY}"
VIAddVersionKey "FileVersion" "${CHARLESS_VERSION}"
VIAddVersionKey "FileDescription" "Charless Windows x64 Setup"
VIAddVersionKey "OriginalFilename" "${SETUP_NAME}"
VIAddVersionKey "LegalCopyright" "Copyright (c) 2025-2026 Saku0512"
OutFile "..\dist\${SETUP_NAME}"
InstallDir "$LOCALAPPDATA\Programs\Charless"
InstallDirRegKey HKCU "${KEY}" "InstallLocation"
Var FreshInstall
Var InstallerLock
RequestExecutionLevel user
SetCompressor /SOLID lzma
!ifdef WITH_DESKTOP
!define MUI_WELCOMEPAGE_TEXT "Charless エディタと CLI（63.exe）をインストールします。$\r$\nWebView2 がない場合は Microsoft から取得します。$\r$\n$\r$\n$INSTDIR"
!else
!define MUI_WELCOMEPAGE_TEXT "Charless コンパイラ（63.exe）をこのユーザー用にインストールし、ユーザーの PATH に追加します。$\r$\n$\r$\nインストール先$\r$\n$INSTDIR"
!endif
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_TEXT "新しいコマンドプロンプトを開いて、63 001.63 でコンパイルできます。$\r$\n$\r$\n生成した 63.out.exe は単体で実行できます。"
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "Japanese"
!insertmacro MUI_LANGUAGE "English"

; Both setup editions and the copied uninstaller share HKCU, PATH and
; the Start Menu. Keep a named handle alive until this process exits.
; Global\ plus the current token SID covers the same user in different
; Windows sessions, without serializing unrelated users.
!macro ACQUIRE_INSTALLER_LOCK
  InitPluginsDir
  ClearErrors
  File /oname=$PLUGINSDIR\path.exe "..\dist\path.exe"
  IfErrors lock_error
  nsExec::ExecToStack /TIMEOUT=10000 '"$PLUGINSDIR\path.exe" user-sid'
  Pop $0
  Pop $1
  StrCmp $0 0 0 lock_error
  StrCmp $1 "" lock_error
  System::Call 'kernel32::CreateMutexW(p 0, i 0, w "Global\Charless.Install.$1") p.r2 ?e'
  Pop $0
  StrCmp $2 0 lock_error
  StrCmp $0 183 lock_exists
  StrCpy $InstallerLock $2
  Goto lock_ready
  lock_exists:
    System::Call 'kernel32::CloseHandle(p r2)'
  lock_error:
    MessageBox MB_OK|MB_ICONSTOP "他の Charless セットアップが実行中か、インストールの排他ロックを取得できません。" /SD IDOK
    SetErrorLevel 1
    Abort
  lock_ready:
!macroend

Function .onInit
  ${If} ${RunningX64}
  ${Else}
    MessageBox MB_OK|MB_ICONSTOP "Windows x64 required" /SD IDOK
    SetErrorLevel 1
    Abort
  ${EndIf}
  !insertmacro ACQUIRE_INSTALLER_LOCK
  ; Both editions own a single installation. Do not let /D replace its
  ; registration while the old directory still has files and a PATH entry.
  ReadRegStr $0 HKCU "${KEY}" "InstallLocation"
  StrCmp $0 "" same_location
  StrCmp $0 "$INSTDIR" same_location
  MessageBox MB_OK|MB_ICONSTOP "既存の Charless と同じフォルダーにインストールしてください。$\r$\n$0" /SD IDOK
  SetErrorLevel 1
  Abort
  same_location:
FunctionEnd

Function un.onInit
  !insertmacro ACQUIRE_INSTALLER_LOCK
  ; Without matching registration a copied/stale uninstaller cannot prove
  ; ownership of the files at its apparent installation directory.
  ReadRegStr $0 HKCU "${KEY}" "InstallLocation"
  StrCmp $0 "" unowned
  StrCmp $0 "$INSTDIR" same_location
  unowned:
  MessageBox MB_OK|MB_ICONSTOP "Charless のインストール登録が見つからないか、インストール先と一致しません。" /SD IDOK
  SetErrorLevel 1
  Abort
  same_location:
FunctionEnd

; Check all existing files before changing any of them. Split the arguments
; into groups so full paths do not exceed NSIS's default string length.
!macro CHECK_NAMES mode error
  ExecWait '"$PLUGINSDIR\path.exe" ${mode} "$INSTDIR\63.exe" "$INSTDIR\fasm.exe"' $0
  IfErrors ${error}
  StrCmp $0 0 0 ${error}
  ExecWait '"$PLUGINSDIR\path.exe" ${mode} "$INSTDIR\Charless.exe" "$INSTDIR\Uninstall.exe"' $0
  IfErrors ${error}
  StrCmp $0 0 0 ${error}
  ExecWait '"$PLUGINSDIR\path.exe" ${mode} "$INSTDIR\LICENSE.txt" "$INSTDIR\FASM-LICENSE.txt"' $0
  IfErrors ${error}
  StrCmp $0 0 0 ${error}
!macroend

!macro PREFLIGHT uninstall
  ClearErrors
  SetOutPath "$TEMP"
  IfErrors files_error
  ; Neither the presence of a file with a familiar name nor the folder
  ; selected via /D establishes its ownership. Check registration again
  ; here, after any confirmation page and before runtime/payload changes.
!if ${uninstall} == 1
  ExecWait '"$PLUGINSDIR\path.exe" uninstall-ownership "$INSTDIR"' $0
  IfErrors ownership_error
  StrCmp $0 2 owned ownership_error
!else
  ExecWait '"$PLUGINSDIR\path.exe" ownership "$INSTDIR"' $0
  IfErrors ownership_error
  StrCmp $0 2 owned
  StrCmp $0 0 0 ownership_error
  !insertmacro CHECK_NAMES absent ownership_error
  ExecWait '"$PLUGINSDIR\path.exe" absent "$SMPROGRAMS\Charless.lnk"' $0
  IfErrors ownership_error
  StrCmp $0 0 0 ownership_error
  StrCpy $FreshInstall 1
  Goto checked
!endif
  owned:
  StrCpy $FreshInstall 0
  !insertmacro CHECK_NAMES check files_error
  ; Verify the shared shortcut itself belongs to this installation rather
  ; than replacing/deleting a link to some other program.
  ExecWait '"$PLUGINSDIR\path.exe" shortcut "$SMPROGRAMS\Charless.lnk" "$INSTDIR\Charless.exe"' $0
  IfErrors ownership_error
  StrCmp $0 0 0 ownership_error
  checked:
!macroend

Section
  !insertmacro PREFLIGHT 0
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
  ClearErrors
  File /oname=$PLUGINSDIR\WebView2Setup.exe "..\dist\WebView2Setup.exe"
  IfErrors runtime_error
  ExecWait '"$PLUGINSDIR\WebView2Setup.exe" /silent /install' $0
  IfErrors runtime_error
  StrCmp $0 0 runtime_ready
  runtime_error:
    MessageBox MB_OK|MB_ICONSTOP "WebView2 のインストールに失敗しました。" /SD IDOK
    SetErrorLevel 1
    Abort
  runtime_ready:
!endif
  ClearErrors
  SetOutPath "$INSTDIR"
  IfErrors files_error
  SetOverwrite try
  ; A new install that fails while extracting the payload must still be
  ; retryable. Establish its registration and uninstaller first, but do
  ; not replace the previous uninstaller early during an update.
  StrCmp $FreshInstall 1 0 payload
  WriteRegStr HKCU "${KEY}" "InstallLocation" "$INSTDIR"
  IfErrors fresh_registration_error
  WriteRegStr HKCU "${KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  IfErrors fresh_registration_error
  WriteRegStr HKCU "${KEY}" "DisplayName" "Charless (63)"
  IfErrors fresh_registration_error
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  IfErrors files_error
  payload:
  File "..\dist\63.exe"
  IfErrors files_error
  File /oname=LICENSE.txt "..\LICENSE"
  IfErrors files_error
  File "..\dist\fasm.exe"
  IfErrors files_error
  File "..\dist\FASM-LICENSE.txt"
  IfErrors files_error
!ifdef WITH_DESKTOP
  File "..\dist\Charless.exe"
  IfErrors files_error
  CreateShortcut "$SMPROGRAMS\Charless.lnk" "$INSTDIR\Charless.exe"
  IfErrors files_error
!else
  ; A CLI-only install over either edition must not leave an older editor.
  ; Remove the verified link before its target so a failed link deletion
  ; leaves the target available for ownership validation on retry.
  Delete "$SMPROGRAMS\Charless.lnk"
  IfErrors files_error
  Delete "$INSTDIR\Charless.exe"
  IfErrors files_error
!endif
  StrCmp $FreshInstall 1 registration_ready
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  IfErrors files_error
  registration_ready:
  WriteRegStr HKCU "${KEY}" "DisplayName" "Charless (63)"
  WriteRegStr HKCU "${KEY}" "DisplayVersion" "${CHARLESS_DISPLAY}"
  WriteRegStr HKCU "${KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKCU "${KEY}" "InstallLocation" "$INSTDIR"
  WriteRegDWORD HKCU "${KEY}" "NoModify" 1
  WriteRegDWORD HKCU "${KEY}" "NoRepair" 1
  IfErrors files_error
  ClearErrors
  ExecWait '"$PLUGINSDIR\path.exe" add "$INSTDIR"' $0
  IfErrors path_error
  ; An unchanged PATH entry may be user-owned or already installer-owned.
  StrCmp $0 2 done
  StrCmp $0 0 0 path_error
  WriteRegDWORD HKCU "${KEY}" "AddedPath" 1
  IfErrors path_ownership_error
  Goto done
  path_ownership_error:
    ; Do not leave an entry we just added without a record of ownership.
    ExecWait '"$PLUGINSDIR\path.exe" remove "$INSTDIR"' $0
  path_error:
    MessageBox MB_OK|MB_ICONSTOP "PATH の更新に失敗しました。$INSTDIR を確認してください。" /SD IDOK
    SetErrorLevel 1
    Abort
  ownership_error:
    MessageBox MB_OK|MB_ICONSTOP "インストール先やショートカットに、Charless と確認できないファイルや登録があります。既存のファイルを確認してください。" /SD IDOK
    SetErrorLevel 1
    Abort
  fresh_registration_error:
    ; No payload has been written yet, and this key was absent at preflight.
    DeleteRegKey HKCU "${KEY}"
  files_error:
    MessageBox MB_OK|MB_ICONSTOP "インストールに失敗しました。Charless と CLI を終了してから再実行してください。" /SD IDOK
    SetErrorLevel 1
    Abort
  done:
SectionEnd

Section "Uninstall"
  ; Clean both editions, including files left by older CLI-only installers.
  ; Preflight also checks the installed uninstaller itself before any changes.
  !insertmacro PREFLIGHT 1

  ; Save a private backup so a failure after removing the installed
  ; uninstaller can restore its registered entry point. If an externally
  ; copied uninstaller is cleaning an already missing original, save that
  ; executable instead.
  IfFileExists "$INSTDIR\Uninstall.exe" backup_installed backup_running
  backup_installed:
    StrCpy $1 "$INSTDIR\Uninstall.exe"
    Goto backup
  backup_running:
    StrCpy $1 "$EXEPATH"
  backup:
    ExecWait '"$PLUGINSDIR\path.exe" copy "$1" "$PLUGINSDIR\Uninstall.exe"' $0
    IfErrors files_error
    StrCmp $0 0 0 files_error

  ; Keep PATH, registration, and the original uninstaller on a deletion
  ; failure. Preflight cannot prevent another process opening a file later.
  Delete "$SMPROGRAMS\Charless.lnk"
  IfErrors files_error
  Delete "$INSTDIR\Charless.exe"
  IfErrors files_error
  Delete "$INSTDIR\63.exe"
  IfErrors files_error
  Delete "$INSTDIR\fasm.exe"
  IfErrors files_error
  Delete "$INSTDIR\LICENSE.txt"
  IfErrors files_error
  Delete "$INSTDIR\FASM-LICENSE.txt"
  IfErrors files_error
  Delete "$INSTDIR\Uninstall.exe"
  IfErrors files_error

  ReadRegDWORD $0 HKCU "${KEY}" "AddedPath"
  StrCmp $0 1 0 registration
  ClearErrors
  ExecWait '"$PLUGINSDIR\path.exe" remove "$INSTDIR"' $0
  IfErrors restore
  StrCmp $0 0 0 restore
  registration:
    ; After the installed files are gone, remove registration. If updating
    ; PATH or the registry fails, put the same uninstaller back for retry.
    ClearErrors
    ReadRegStr $0 HKCU "${KEY}" "InstallLocation"
    StrCmp $0 "" removed
    DeleteRegKey HKCU "${KEY}"
    IfErrors restore
  removed:
    ; Preserve unrelated files in the installation directory.
    RMDir "$INSTDIR"
    Goto done
  restore:
    ClearErrors
    ExecWait '"$PLUGINSDIR\path.exe" copy "$PLUGINSDIR\Uninstall.exe" "$INSTDIR\Uninstall.exe"' $0
    IfErrors restore_error
    StrCmp $0 0 files_error restore_error
  restore_error:
    MessageBox MB_OK|MB_ICONSTOP "アンインストーラーの復元に失敗しました。Charless を再インストールしてください。" /SD IDOK
    SetErrorLevel 1
    Abort
  ownership_error:
    MessageBox MB_OK|MB_ICONSTOP "Charless の登録やショートカットの所有を確認できないため、アンインストールを中止しました。" /SD IDOK
    SetErrorLevel 1
    Abort
  files_error:
    MessageBox MB_OK|MB_ICONSTOP "アンインストールに失敗しました。Charless と CLI を終了してから、アンインストールを再実行してください。" /SD IDOK
    SetErrorLevel 1
    Abort
  done:
SectionEnd
