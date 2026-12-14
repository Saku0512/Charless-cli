@echo off
setlocal
set "base=https://github.com/Saku0512/Charless-cli/releases/latest/download"
set "stage=%TEMP%\Charless-%RANDOM%-%RANDOM%"
mkdir "%stage%" || exit /b 1
set "setup=%stage%\Charless-Setup.exe"
curl.exe -fsSL --retry 3 "%base%/Charless-Setup.exe" -o "%setup%" || goto fail
curl.exe -fsSL --retry 3 "%base%/Charless-Setup.exe.sha256" -o "%setup%.sha256" || goto fail
powershell.exe -NoProfile -NonInteractive -Command "$ErrorActionPreference = 'Stop'; $sig = Get-AuthenticodeSignature -LiteralPath $env:setup; if ($sig.Status -ne 'Valid' -or $sig.SignatureType -ne 'Authenticode' -or !$sig.TimeStamperCertificate) { exit 1 }; $hash = (Get-Content -LiteralPath ($env:setup + '.sha256') -Raw).Split(' ')[0]; if (!$hash -or (Get-FileHash -LiteralPath $env:setup -Algorithm SHA256).Hash -ne $hash) { exit 1 }" || goto fail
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
