@echo off
setlocal DisableDelayedExpansion
set "base=https://github.com/Saku0512/Charless-cli/releases/latest/download"
set "stage=%TEMP%\Charless-%RANDOM%-%RANDOM%"
mkdir "%stage%" || exit /b 1
set "setup=%stage%\Charless-Setup.exe"
curl.exe -fsSL --retry 3 "%base%/Charless-Setup.exe" -o "%setup%" || goto fail
curl.exe -fsSL --retry 3 "%base%/Charless-Setup.exe.sha256" -o "%setup%.sha256" || goto fail
powershell.exe -NoProfile -NonInteractive -Command "$ErrorActionPreference = 'Stop'; $sha = [Security.Cryptography.SHA256]::Create(); try { $bytes = $sha.ComputeHash([IO.File]::ReadAllBytes($env:setup)); $hash = [BitConverter]::ToString($bytes).Replace('-', ''); $expected = [IO.File]::ReadAllText($env:setup + '.sha256').TrimEnd(); if ($expected -ne ($hash + '  Charless-Setup.exe')) { exit 1 } } finally { $sha.Dispose() }" || goto fail
echo This installer is unsigned. SHA-256 matched the release checksum but cannot verify the publisher.
echo Installing Charless in "%LOCALAPPDATA%\Programs\Charless" and updating your user PATH.
start "" /wait "%setup%" /S || goto fail
echo Charless installed. Open a new terminal to use 63.exe.
set "result=0"
goto cleanup
:fail
echo Charless download, verification or setup failed. 1>&2
set "result=1"
:cleanup
del /q "%setup%" "%setup%.sha256" 2>nul
rmdir "%stage%"
exit /b %result%
