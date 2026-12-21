# Exercise real NSIS editions on a clean Windows x64 runner.
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$dist = (Resolve-Path "$PSScriptRoot\..\dist").Path
$guiSetup = Join-Path $dist 'Charless-Setup.exe'
$cliSetup = Join-Path $dist 'Charless-CLI-Setup.exe'
$key = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\Charless'
$root = "$env:LOCALAPPDATA\Programs\Charless"
$shortcut = Join-Path ([Environment]::GetFolderPath('Programs')) 'Charless.lnk'
$before = [Environment]::GetEnvironmentVariable('Path', 'User')
$beforeEntries = @(([string]$before).Split(';'))
if ((Test-Path $key) -or (Test-Path $root) -or (Test-Path $shortcut) -or $beforeEntries -contains $root) {
    throw 'Refusing to modify an existing Charless installation'
}
$work = Join-Path $env:TEMP ("Charless installer lifecycle " + [guid]::NewGuid())
New-Item -ItemType Directory $work | Out-Null

function Run-Setup($file, $arguments = '/S') {
    $run = Start-Process -FilePath $file -ArgumentList $arguments -PassThru
    if (!$run.WaitForExit(180000)) {
        $run.Kill()
        throw "Setup timed out: $file"
    }
    return $run.ExitCode
}

function Run-Uninstall($directory) {
    # NSIS normally launches an asynchronous copy of the uninstaller. Execute
    # a copy ourselves with _?= to wait for and check the actual exit status.
    $copy = Join-Path $work 'uninstall-copy.exe'
    Copy-Item -LiteralPath "$directory\Uninstall.exe" -Destination $copy -Force
    try {
        return (Run-Setup $copy "/S _?=$directory")
    } finally {
        Remove-Item -LiteralPath $copy -Force
    }
}

function Assert-Registration($directory, $owned = $true) {
    $entry = Get-ItemProperty -LiteralPath $key
    if ($entry.InstallLocation -ne $directory -or $entry.UninstallString -ne ('"' + $directory + '\Uninstall.exe"') -or
        $entry.DisplayVersion -cne $display -or ($owned -and $entry.AddedPath -ne 1) -or
        (!$owned -and $entry.AddedPath -eq 1) -or !(Test-Path "$directory\Uninstall.exe")) {
        throw "Incorrect uninstall registration for $directory"
    }
    $path = [Environment]::GetEnvironmentVariable('Path', 'User')
    if (@(([string]$path).Split(';') | Where-Object { $_ -eq $directory }).Count -ne 1) {
        throw "Missing or duplicated PATH entry for $directory"
    }
}
function Assert-Installed($directory, $desktop, $owned = $true) {
    Assert-Registration $directory $owned
    foreach ($name in '63.exe', 'fasm.exe', 'LICENSE.txt', 'FASM-LICENSE.txt') {
        if (!(Test-Path "$directory\$name" -PathType Leaf)) { throw "Missing $name" }
    }
    if ((Test-Path "$directory\Charless.exe") -ne $desktop -or (Test-Path $shortcut) -ne $desktop) {
        throw 'Wrong GUI payload or Start Menu shortcut'
    }
    if ($desktop) {
        $link = (New-Object -ComObject WScript.Shell).CreateShortcut($shortcut)
        if ($link.TargetPath -ne "$directory\Charless.exe") { throw 'Incorrect shortcut target' }
    }
}
function Assert-Uninstalled($directory, $expectedPath) {
    if ((Test-Path $key) -or (Test-Path $shortcut)) { throw 'Uninstall registration or shortcut left behind' }
    foreach ($name in '63.exe', 'fasm.exe', 'LICENSE.txt', 'FASM-LICENSE.txt', 'Charless.exe', 'Uninstall.exe') {
        if (Test-Path "$directory\$name") { throw "Uninstall left $name" }
    }
    if ([string][Environment]::GetEnvironmentVariable('Path', 'User') -cne [string]$expectedPath) {
        throw 'Uninstall did not restore PATH'
    }
}

try {
    # Verify metadata and checksums of each independently named distribution.
    $display = [Diagnostics.FileVersionInfo]::GetVersionInfo($guiSetup).ProductVersion
    foreach ($installer in $guiSetup, $cliSetup) {
        $name = Split-Path $installer -Leaf
        $info = [Diagnostics.FileVersionInfo]::GetVersionInfo($installer)
        $hash = (Get-FileHash -LiteralPath $installer -Algorithm SHA256).Hash
        $expected = (Get-Content -LiteralPath "$installer.sha256" -Raw).Trim()
        if ($info.OriginalFilename -cne $name -or $info.ProductVersion -cne $display -or $expected -ne "$hash  $name") {
            throw "Wrong metadata or checksum for $name"
        }
    }

    # Clean CLI-only install and replacement by the combined distribution.
    if ((Run-Setup $cliSetup) -ne 0) { throw 'CLI-only install failed' }
    Assert-Installed $root $false
    $oldUninstallHash = (Get-FileHash -LiteralPath "$root\Uninstall.exe").Hash
    $lock = [IO.File]::Open("$root\63.exe", 'Open', 'Read', 'Read')
    try {
        if ((Run-Setup $guiSetup) -eq 0) { throw 'Locked CLI upgrade reported success' }
        Assert-Installed $root $false
        if ((Get-FileHash -LiteralPath "$root\Uninstall.exe").Hash -ne $oldUninstallHash) {
            throw 'Failed upgrade replaced the old uninstaller'
        }
    } finally {
        $lock.Dispose()
    }
    if ((Run-Setup $guiSetup) -ne 0) { throw 'CLI-to-GUI update failed' }
    Assert-Installed $root $true

    # Hold a real Windows sharing lock instead of depending on GUI launch
    # timing or on WebView2 staying open in a headless CI session.
    $lock = [IO.File]::Open("$root\Charless.exe", 'Open', 'Read', 'Read')
    try {
        if ((Run-Setup $cliSetup) -eq 0) { throw 'Locked GUI downgrade reported success' }
        Assert-Installed $root $true
        if ((Run-Uninstall $root) -eq 0) { throw 'Locked GUI uninstall reported success' }
        Assert-Installed $root $true
    } finally {
        $lock.Dispose()
    }

    # An installed uninstaller can itself be held open by another process.
    # The copied uninstaller must fail before discarding its retry state.
    $lock = [IO.File]::Open("$root\Uninstall.exe", 'Open', 'Read', 'Read')
    try {
        if ((Run-Uninstall $root) -eq 0) { throw 'Locked uninstaller reported success' }
        Assert-Installed $root $true
    } finally {
        $lock.Dispose()
    }

    $oldUninstallHash = (Get-FileHash -LiteralPath "$root\Uninstall.exe").Hash
    $oldGuiHash = (Get-FileHash -LiteralPath "$root\Charless.exe").Hash
    $lock = [IO.File]::Open("$root\63.exe", 'Open', 'Read', 'Read')
    try {
        if ((Run-Setup $cliSetup) -eq 0) { throw 'Locked CLI downgrade reported success' }
        Assert-Installed $root $true
        if ((Get-FileHash -LiteralPath "$root\Uninstall.exe").Hash -ne $oldUninstallHash -or
            (Get-FileHash -LiteralPath "$root\Charless.exe").Hash -ne $oldGuiHash) {
            throw 'Failed downgrade changed the installed GUI or uninstaller'
        }
    } finally {
        $lock.Dispose()
    }

    # Downgrade after closing the editor. Save its files to reproduce the
    # orphaned GUI that an old CLI-only setup could have left behind.
    Copy-Item -LiteralPath "$root\Charless.exe" -Destination $work
    Copy-Item -LiteralPath $shortcut -Destination $work
    if ((Run-Setup $cliSetup) -ne 0) { throw 'GUI-to-CLI update failed' }
    Assert-Installed $root $false
    if ((Run-Setup $cliSetup) -ne 0) { throw 'CLI-only reinstall failed' }
    Assert-Installed $root $false

    # Uninstaller from the CLI edition must remove legacy GUI leftovers too.
    Copy-Item -LiteralPath "$work\Charless.exe" -Destination $root
    Copy-Item -LiteralPath "$work\Charless.lnk" -Destination $shortcut
    $lock = [IO.File]::Open("$root\63.exe", 'Open', 'Read', 'Read')
    try {
        if ((Run-Uninstall $root) -eq 0) { throw 'Locked CLI uninstall reported success' }
        Assert-Installed $root $true
    } finally {
        $lock.Dispose()
    }
    # The failed preflight leaves the installed files in place for retry.
    if ((Run-Uninstall $root) -ne 0) { throw 'Uninstall retry failed' }
    Assert-Uninstalled $root $before

    # Fail PATH cleanup after file deletion, and ensure the registered
    # uninstaller was restored from the private backup for a later retry.
    if ((Run-Setup $cliSetup) -ne 0) { throw 'CLI reinstall for PATH failure test failed' }
    $oldUninstallHash = (Get-FileHash -LiteralPath "$root\Uninstall.exe").Hash
    $environmentKey = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey('Environment', $true)
    $pathKind = $environmentKey.GetValueKind('Path')
    $pathValue = $environmentKey.GetValue('Path', $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
    try {
        # The helper deliberately rejects registry PATH values of other types.
        $environmentKey.SetValue('Path', 1, [Microsoft.Win32.RegistryValueKind]::DWord)
        if ((Run-Uninstall $root) -eq 0) { throw 'Invalid PATH type accepted on uninstall' }
        if (!(Test-Path $key) -or !(Test-Path "$root\Uninstall.exe") -or
            (Get-FileHash -LiteralPath "$root\Uninstall.exe").Hash -ne $oldUninstallHash) {
            throw 'PATH failure did not restore the registered uninstaller for retry'
        }
    } finally {
        $environmentKey.SetValue('Path', $pathValue, $pathKind)
        $environmentKey.Dispose()
    }
    Assert-Registration $root
    if ((Run-Uninstall $root) -ne 0) { throw 'Retry after PATH failure failed' }
    Assert-Uninstalled $root $before

    # An older installation may live at a non-default /D location. Preserve
    # its PATH ownership and root on a normal update; reject a relocation.
    $custom = Join-Path $work 'custom directory'
    $ownedPath = if ([string]$before) { "$before;$custom" } else { $custom }
    [Environment]::SetEnvironmentVariable('Path', $ownedPath, 'User')
    if ((Run-Setup $cliSetup "/S /D=$custom") -ne 0) { throw 'Custom CLI install failed' }
    Assert-Installed $custom $false $false
    if ((Run-Setup $guiSetup) -ne 0) { throw 'Custom directory GUI update failed' }
    Assert-Installed $custom $true $false
    if ((Run-Setup $cliSetup "/S /D=$root") -eq 0) { throw 'Second install location was accepted' }
    if (Test-Path $root) { throw 'Second install location created' }
    Assert-Installed $custom $true $false
    if ((Run-Setup $cliSetup) -ne 0) { throw 'Custom directory CLI update failed' }
    Assert-Installed $custom $false $false
    if ((Run-Uninstall $custom) -ne 0) { throw 'Custom directory uninstall failed' }
    Assert-Uninstalled $custom $ownedPath
} finally {
    # Best-effort teardown if an assertion failed.
    try {
        if (Test-Path $key) {
            $directory = (Get-ItemProperty -LiteralPath $key).InstallLocation
            if (($directory -eq $root -or $directory -eq $custom) -and (Test-Path "$directory\Uninstall.exe")) {
                $null = Run-Uninstall $directory
            }
        }
    } finally {
        [Environment]::SetEnvironmentVariable('Path', $before, 'User')
        Remove-Item -LiteralPath $work -Recurse -Force
    }
}
exit 0
