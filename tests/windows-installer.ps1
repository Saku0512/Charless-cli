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

# WScript may render a valid shortcut path using an 8.3 component. Expand
# both existing paths rather than accepting a different file with equal bytes.
Add-Type -TypeDefinition @'
using System.Runtime.InteropServices;
using System.Text;
public static class InstallerPath {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, ExactSpelling = true, SetLastError = true)]
    public static extern uint GetLongPathNameW(string path, StringBuilder result, uint size);
}
'@
function Get-LongPath($path) {
    $buffer = [Text.StringBuilder]::new(32768)
    $size = [InstallerPath]::GetLongPathNameW([IO.Path]::GetFullPath($path), $buffer, [uint32]$buffer.Capacity)
    if (!$size -or $size -ge $buffer.Capacity) { throw "Cannot normalize path '$path'" }
    return $buffer.ToString()
}

function Run-Setup($file, $arguments = '/S') {
    Write-Host "Starting '$file' $arguments"
    $run = Start-Process -FilePath $file -ArgumentList $arguments -PassThru
    if (!$run.WaitForExit(180000)) {
        $run.Kill()
        throw "Setup timed out: $file"
    }
    Write-Host "Installer exit code: $($run.ExitCode)"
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
    Write-Host "Checking installation '$directory' (desktop=$desktop; PATH owned=$owned)"
    Assert-Registration $directory $owned
    foreach ($name in '63.exe', 'fasm.exe', 'LICENSE.txt', 'FASM-LICENSE.txt') {
        if (!(Test-Path "$directory\$name" -PathType Leaf)) { throw "Missing $name" }
    }
    if ((Test-Path "$directory\Charless.exe") -ne $desktop -or (Test-Path $shortcut) -ne $desktop) {
        throw 'Wrong GUI payload or Start Menu shortcut'
    }
    if ($desktop) {
        $link = (New-Object -ComObject WScript.Shell).CreateShortcut($shortcut)
        $target = [string]$link.TargetPath
        $expectedTarget = Join-Path $directory 'Charless.exe'
        Write-Host "Shortcut '$shortcut': actual '$target', expected '$expectedTarget'"
        if (!$target -or ![IO.Path]::IsPathFullyQualified($target) -or
            !(Test-Path -LiteralPath $target -PathType Leaf) -or
            (Get-LongPath $target) -ine (Get-LongPath $expectedTarget)) {
            throw "Incorrect shortcut target: '$target'; expected '$expectedTarget'"
        }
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

    Write-Host "Phase: concurrent installer contention"
    # A user may start a CLI and GUI install at once, possibly from two
    # sessions. Hold the same per-user global lock while running both setup
    # editions: neither may create a new registration or claim its root.
    $sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
    $mutexName = "Global\Charless.Install.$sid"
    $lockCreated = $false
    $installerLock = [Threading.Mutex]::new($false, $mutexName, [ref]$lockCreated)
    if (!$lockCreated) { $installerLock.Dispose(); throw 'An installer is already active' }
    try {
        foreach ($installer in $cliSetup, $guiSetup) {
            $destination = Join-Path $work ('concurrent ' + (Split-Path $installer -Leaf))
            if ((Run-Setup $installer "/S /D=$destination") -eq 0 -or
                (Test-Path $destination) -or (Test-Path $key) -or (Test-Path $shortcut) -or
                [string][Environment]::GetEnvironmentVariable('Path', 'User') -cne [string]$before) {
                throw 'Install did not serialize against another active installer'
            }
        }
    } finally { $installerLock.Dispose() }

    # A literal %NAME% directory exists on NTFS, but REG_EXPAND_SZ PATH
    # would expand that component into a different path when read.
    $percentRoot = Join-Path $work 'literal %TEMP% folder'
    foreach ($installer in $cliSetup, $guiSetup) {
        if ((Run-Setup $installer "/S /D=$percentRoot") -eq 0 -or
            (Test-Path $percentRoot) -or (Test-Path $key) -or (Test-Path $shortcut) -or
            [string][Environment]::GetEnvironmentVariable('Path', 'User') -cne [string]$before) {
            throw 'Install accepted an ambiguous percent-containing PATH directory'
        }
    }

    Write-Host "Phase: unregistered destination collisions"
    # /D may select a directory which does not belong to Charless. Exercise
    # each reserved name independently in both editions, not a group where
    # one rejected file could hide an overwrite of another.
    $names = '63.exe', 'fasm.exe', 'LICENSE.txt', 'FASM-LICENSE.txt', 'Charless.exe', 'Uninstall.exe'
    $collision = Join-Path $work 'unregistered directory'
    New-Item -ItemType Directory -Path $collision | Out-Null
    foreach ($name in $names) {
        $file = Join-Path $collision $name
        [IO.File]::WriteAllText($file, "unrelated $name")
        $hash = (Get-FileHash -LiteralPath $file).Hash
        foreach ($installer in $cliSetup, $guiSetup) {
            if ((Run-Setup $installer "/S /D=$collision") -eq 0) {
                throw "Unregistered installation accepted existing $name"
            }
            if ((Get-FileHash -LiteralPath $file).Hash -ne $hash -or
                @(Get-ChildItem -LiteralPath $collision -Force).Count -ne 1 -or
                (Test-Path $key) -or (Test-Path $shortcut) -or
                [string][Environment]::GetEnvironmentVariable('Path', 'User') -cne [string]$before) {
                throw "Failed setup modified an unowned destination: $name"
            }
        }
        Remove-Item -LiteralPath $file
    }
    $licenseDirectory = Join-Path $collision 'LICENSE.txt'
    New-Item -ItemType Directory -Path $licenseDirectory | Out-Null
    Set-Content -LiteralPath "$licenseDirectory\keep.txt" -Value 'unrelated data'
    if ((Run-Setup $cliSetup "/S /D=$collision") -eq 0 -or
        (Get-Content -LiteralPath "$licenseDirectory\keep.txt") -ne 'unrelated data' -or
        @(Get-ChildItem -LiteralPath $collision -Force).Count -ne 1 -or (Test-Path $key)) {
        throw 'Unregistered setup accepted a directory at a reserved name'
    }
    Remove-Item -LiteralPath $licenseDirectory -Recurse

    Write-Host "Phase: unregistered root and intermediate junction refusal"
    # Even an otherwise empty target with no reserved names must not become
    # an installation via a redirected directory. A junction does not need
    # elevated privileges or Developer Mode on the Windows CI runner.
    $redirect = Join-Path $work 'unregistered junction target'
    $junction = Join-Path $work 'unregistered junction'
    New-Item -ItemType Directory -Path $redirect | Out-Null
    $sentinel = Join-Path $redirect 'keep.txt'
    Set-Content -LiteralPath $sentinel -Value 'unrelated data'
    $sentinelHash = (Get-FileHash -LiteralPath $sentinel).Hash
    New-Item -ItemType Junction -Path $junction -Target $redirect | Out-Null
    try {
        foreach ($directory in $junction, (Join-Path $junction 'new directory')) {
            foreach ($installer in $cliSetup, $guiSetup) {
                if ((Run-Setup $installer "/S /D=$directory") -eq 0 -or
                    @(Get-ChildItem -LiteralPath $redirect -Force).Count -ne 1 -or
                    (Get-FileHash -LiteralPath $sentinel).Hash -ne $sentinelHash -or
                    (Test-Path $key) -or (Test-Path $shortcut) -or
                    [string][Environment]::GetEnvironmentVariable('Path', 'User') -cne [string]$before) {
                    throw 'Fresh setup accepted a directory redirected by a junction'
                }
            }
        }
    } finally {
        # Remove the reparse-point directory itself, not its target.
        [IO.Directory]::Delete($junction)
    }

    Write-Host "Phase: unrelated Start Menu shortcut"
    function New-UnrelatedShortcut {
        $link = (New-Object -ComObject WScript.Shell).CreateShortcut($shortcut)
        $link.TargetPath = Join-Path $env:WINDIR 'System32\notepad.exe'
        $link.Save()
    }
    New-UnrelatedShortcut
    $shortcutHash = (Get-FileHash -LiteralPath $shortcut).Hash
    try {
        foreach ($installer in $cliSetup, $guiSetup) {
            if ((Run-Setup $installer "/S /D=$collision") -eq 0 -or
                (Get-FileHash -LiteralPath $shortcut).Hash -ne $shortcutHash -or
                @(Get-ChildItem -LiteralPath $collision -Force).Count -ne 0 -or
                (Test-Path $key) -or
                [string][Environment]::GetEnvironmentVariable('Path', 'User') -cne [string]$before) {
                throw 'Unregistered setup altered an unrelated Start Menu shortcut'
            }
        }
    } finally {
        Remove-Item -LiteralPath $shortcut
    }
    # An existing but incomplete uninstall key is ambiguous, not a fresh
    # install or a valid update. Do not overwrite it, even in an empty root.
    New-Item -Path $key | Out-Null
    New-ItemProperty -LiteralPath $key -Name 'UninstallString' -Value 'unrelated.exe' | Out-Null
    try {
        if ((Run-Setup $cliSetup "/S /D=$collision") -eq 0 -or
            (Get-ItemPropertyValue -LiteralPath $key -Name 'UninstallString') -ne 'unrelated.exe' -or
            @(Get-ChildItem -LiteralPath $collision -Force).Count -ne 0) {
            throw 'Setup accepted a malformed installation registration'
        }
    } finally {
        Remove-Item -LiteralPath $key -Recurse
    }

    Write-Host "Phase: CLI install, locked upgrade, GUI upgrade"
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

    # Hold the lock again after installation. Updates and copied
    # uninstallers must share the very same lock as fresh setup.
    $installerLock = [Threading.Mutex]::new($false, $mutexName, [ref]$lockCreated)
    if (!$lockCreated) { $installerLock.Dispose(); throw 'An installer is already active' }
    try {
        $oldGuiHash = (Get-FileHash -LiteralPath "$root\Charless.exe").Hash
        $oldUninstallHash = (Get-FileHash -LiteralPath "$root\Uninstall.exe").Hash
        if ((Run-Setup $cliSetup) -eq 0 -or (Run-Setup $guiSetup) -eq 0 -or
            (Run-Uninstall $root) -eq 0) {
            throw 'Update or uninstall did not serialize against an active installer'
        }
        Assert-Installed $root $true
        if ((Get-FileHash -LiteralPath "$root\Charless.exe").Hash -ne $oldGuiHash -or
            (Get-FileHash -LiteralPath "$root\Uninstall.exe").Hash -ne $oldUninstallHash) {
            throw 'Contending setup or uninstall modified an installed file'
        }
    } finally { $installerLock.Dispose() }

    Write-Host "Phase: locked GUI downgrade and uninstall"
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

    Write-Host "Phase: locked uninstaller"
    # An installed uninstaller can itself be held open by another process.
    # The copied uninstaller must fail before discarding its retry state.
    $lock = [IO.File]::Open("$root\Uninstall.exe", 'Open', 'Read', 'Read')
    try {
        if ((Run-Uninstall $root) -eq 0) { throw 'Locked uninstaller reported success' }
        Assert-Installed $root $true
    } finally {
        $lock.Dispose()
    }

    Write-Host "Phase: locked CLI downgrade"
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

    Write-Host "Phase: GUI-to-CLI downgrade and reinstall"
    # Save the editor to reproduce the orphaned GUI an old CLI setup could leave behind.
    Copy-Item -LiteralPath "$root\Charless.exe" -Destination $work
    if ((Run-Setup $cliSetup) -ne 0) { throw 'GUI-to-CLI update failed' }
    Assert-Installed $root $false
    if ((Run-Setup $cliSetup) -ne 0) { throw 'CLI-only reinstall failed' }
    Assert-Installed $root $false

    Write-Host "Phase: legacy GUI leftovers, locked uninstall and retry"
    # Recreate the legacy GUI shortcut against the restored installed editor.
    # Copying a .lnk alongside a backup EXE can let Shell link tracking
    # resolve the shortcut to the backup, rather than the intended install.
    Copy-Item -LiteralPath "$work\Charless.exe" -Destination $root
    $link = (New-Object -ComObject WScript.Shell).CreateShortcut($shortcut)
    $link.TargetPath = Join-Path $root 'Charless.exe'
    $link.WorkingDirectory = $root
    $link.Save()
    Assert-Installed $root $true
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

    Write-Host "Phase: stale uninstaller refusal and registered copied recovery"
    if ((Run-Setup $cliSetup) -ne 0) { throw 'CLI install for copied recovery failed' }
    Assert-Installed $root $false
    $saved = Join-Path $work 'saved-Uninstall.exe'
    Copy-Item -LiteralPath "$root\Uninstall.exe" -Destination $saved

    # InstallLocation alone is not a complete uninstall registration.
    $oldCommand = (Get-ItemPropertyValue -LiteralPath $key -Name 'UninstallString')
    Set-ItemProperty -LiteralPath $key -Name 'UninstallString' -Value 'unrelated.exe'
    $cliHash = (Get-FileHash -LiteralPath "$root\63.exe").Hash
    try {
        if ((Run-Setup $cliSetup) -eq 0 -or (Run-Uninstall $root) -eq 0 -or
            (Get-FileHash -LiteralPath "$root\63.exe").Hash -ne $cliHash -or
            (Get-ItemPropertyValue -LiteralPath $key -Name 'UninstallString') -ne 'unrelated.exe') {
            throw 'Update or uninstall accepted an inconsistent registration'
        }
    } finally {
        Set-ItemProperty -LiteralPath $key -Name 'UninstallString' -Value $oldCommand
    }
    Assert-Installed $root $false

    # A shared .lnk can be replaced independently of the registered payload.
    # Mismatched targets must not be overwritten or removed during either
    # edition transition or uninstall.
    New-UnrelatedShortcut
    $shortcutHash = (Get-FileHash -LiteralPath $shortcut).Hash
    $cliHash = (Get-FileHash -LiteralPath "$root\63.exe").Hash
    try {
        foreach ($installer in $cliSetup, $guiSetup) {
            if ((Run-Setup $installer) -eq 0) { throw 'Upgrade accepted an unrelated shortcut' }
        }
        if ((Run-Uninstall $root) -eq 0) { throw 'Uninstall accepted an unrelated shortcut' }
        Assert-Registration $root
        if ((Get-FileHash -LiteralPath $shortcut).Hash -ne $shortcutHash -or
            (Get-FileHash -LiteralPath "$root\63.exe").Hash -ne $cliHash) {
            throw 'Failed update or uninstall modified an unrelated shortcut or installed CLI'
        }
    } finally {
        Remove-Item -LiteralPath $shortcut
    }

    # An installed filename can also be changed to a hardlink to unrelated
    # data. A new setup must not write through such an alias.
    $linkedFile = Join-Path $root 'unrelated license'
    Set-Content -LiteralPath $linkedFile -Value 'unrelated license'
    $linkedHash = (Get-FileHash -LiteralPath $linkedFile).Hash
    $savedLicense = Join-Path $work 'original-license'
    Move-Item -LiteralPath "$root\LICENSE.txt" -Destination $savedLicense
    New-Item -ItemType HardLink -Path "$root\LICENSE.txt" -Target $linkedFile | Out-Null
    try {
        if ((Run-Setup $cliSetup) -eq 0 -or (Run-Uninstall $root) -eq 0 -or
            (Get-FileHash -LiteralPath $linkedFile).Hash -ne $linkedHash -or
            (Get-FileHash -LiteralPath "$root\63.exe").Hash -ne $cliHash) {
            throw 'Update or uninstall accepted a hardlinked payload'
        }
        Assert-Registration $root
    } finally {
        Remove-Item -LiteralPath "$root\LICENSE.txt"
        Move-Item -LiteralPath $savedLicense -Destination "$root\LICENSE.txt"
        Remove-Item -LiteralPath $linkedFile
    }

    # With matching valid registration a real copied uninstaller can recover
    # an installation whose original uninstall executable has been removed.
    Remove-Item -LiteralPath "$root\Uninstall.exe"
    if ((Run-Setup $saved "/S _?=$root") -ne 0) { throw 'Registered copied uninstall failed' }
    Assert-Uninstalled $root $before

    # In contrast, the same genuine uninstaller in an unregistered folder
    # proves nothing about the other files. Do not remove those files, the
    # uninstaller, a shared shortcut, or a user-owned PATH entry.
    foreach ($name in $names) {
        [IO.File]::WriteAllText((Join-Path $collision $name), "unrelated $name")
    }
    Copy-Item -LiteralPath $saved -Destination "$collision\Uninstall.exe" -Force
    $hashes = @{}
    foreach ($name in $names) { $hashes[$name] = (Get-FileHash -LiteralPath "$collision\$name").Hash }
    New-UnrelatedShortcut
    $shortcutHash = (Get-FileHash -LiteralPath $shortcut).Hash
    $stalePath = if ([string]$before) { "$before;$collision" } else { $collision }
    [Environment]::SetEnvironmentVariable('Path', $stalePath, 'User')
    try {
        if ((Run-Setup $saved "/S _?=$collision") -eq 0) {
            throw 'Unregistered stale uninstaller accepted an unrelated directory'
        }
        foreach ($name in $names) {
            if ((Get-FileHash -LiteralPath "$collision\$name").Hash -ne $hashes[$name]) {
                throw "Unregistered stale uninstall modified $name"
            }
        }
        if ((Test-Path $key) -or (Get-FileHash -LiteralPath $shortcut).Hash -ne $shortcutHash -or
            [string][Environment]::GetEnvironmentVariable('Path', 'User') -cne $stalePath) {
            throw 'Unregistered stale uninstall changed PATH, shortcut or registration'
        }
    } finally {
        Remove-Item -LiteralPath $shortcut
        [Environment]::SetEnvironmentVariable('Path', $before, 'User')
        Remove-Item -LiteralPath $collision -Recurse
    }

    Write-Host "Phase: PATH failure and uninstall retry"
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

    Write-Host "Phase: failed first setup remains retryable"
    # A fresh setup that writes payloads but cannot add PATH still provides
    # its own valid registration. Re-running setup after correcting the PATH
    # must recognize the partial installation as owned, rather than reject
    # its files as unrelated.
    $environmentKey = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey('Environment', $true)
    $pathPresent = $environmentKey.GetValueNames() -contains 'Path'
    if ($pathPresent) {
        $pathKind = $environmentKey.GetValueKind('Path')
        $pathValue = $environmentKey.GetValue('Path', $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
    }
    try {
        $environmentKey.SetValue('Path', 1, [Microsoft.Win32.RegistryValueKind]::DWord)
        if ((Run-Setup $cliSetup) -eq 0) { throw 'Invalid PATH type accepted during first install' }
        $entry = Get-ItemProperty -LiteralPath $key
        if ($entry.InstallLocation -ne $root -or $entry.UninstallString -ne ('"' + $root + '\Uninstall.exe"') -or
            $entry.AddedPath -eq 1 -or !(Test-Path "$root\Uninstall.exe") -or !(Test-Path "$root\63.exe")) {
            throw 'Failed initial setup did not preserve its retry state'
        }
    } finally {
        if ($pathPresent) { $environmentKey.SetValue('Path', $pathValue, $pathKind) }
        else { $environmentKey.DeleteValue('Path', $false) }
        $environmentKey.Dispose()
    }
    if ((Run-Setup $cliSetup) -ne 0) { throw 'Retry after first installation PATH failure failed' }
    Assert-Installed $root $false
    if ((Run-Uninstall $root) -ne 0) { throw 'Uninstall after first installation retry failed' }
    Assert-Uninstalled $root $before

    Write-Host "Phase: custom root, user-owned PATH and relocation rejection"
    # An older installation may live at a non-default /D location. Preserve
    # its PATH ownership and root on a normal update; reject a relocation.
    $customParent = Join-Path $work 'custom parent'
    $custom = Join-Path $customParent 'custom directory'
    New-Item -ItemType Directory -Path $custom -Force | Out-Null
    $otherFile = Join-Path $custom 'unrelated.txt'
    Set-Content -LiteralPath $otherFile -Value 'user data'
    $otherHash = (Get-FileHash -LiteralPath $otherFile).Hash
    $ownedPath = if ([string]$before) { "$before;$custom" } else { $custom }
    [Environment]::SetEnvironmentVariable('Path', $ownedPath, 'User')
    if ((Run-Setup $cliSetup "/S /D=$custom") -ne 0) { throw 'Custom CLI install failed' }
    Assert-Installed $custom $false $false

    Write-Host "Phase: registered root and intermediate junction refusal"
    # Registration still points at $custom (and the CLI edition has no
    # shortcut). Redirect its root, or an intermediate directory, to a
    # different set of ordinary single-link files with the reserved names.
    # Use a genuine copied uninstaller, not the unrelated decoy executable.
    $redirectParent = Join-Path $work 'registered junction target parent'
    $redirect = Join-Path $redirectParent 'custom directory'
    New-Item -ItemType Directory -Path $redirect -Force | Out-Null
    $copiedUninstaller = Join-Path $work 'registered-copy.exe'
    Copy-Item -LiteralPath "$custom\Uninstall.exe" -Destination $copiedUninstaller
    $hashes = @{}
    foreach ($name in $names) {
        $file = Join-Path $redirect $name
        [IO.File]::WriteAllText($file, "unrelated $name")
        $hashes[$name] = (Get-FileHash -LiteralPath $file).Hash
    }
    foreach ($case in @(@{ Path = $custom; Target = $redirect }, @{ Path = $customParent; Target = $redirectParent })) {
        $obstruction = $case.Path
        $retained = "$obstruction retained"
        Move-Item -LiteralPath $obstruction -Destination $retained
        try {
            New-Item -ItemType Junction -Path $obstruction -Target $case.Target | Out-Null
            try {
                foreach ($installer in $cliSetup, $guiSetup) {
                    if ((Run-Setup $installer) -eq 0) { throw 'Upgrade accepted a junction in its registered installation path' }
                }
                if ((Run-Setup $copiedUninstaller "/S _?=$custom") -eq 0) {
                    throw 'Uninstall accepted a junction in its registered installation path'
                }
                foreach ($name in $names) {
                    if ((Get-FileHash -LiteralPath (Join-Path $redirect $name)).Hash -ne $hashes[$name]) {
                        throw "Installer modified an unrelated file via a junction: $name"
                    }
                }
                if (@(Get-ChildItem -LiteralPath $redirect -Force).Count -ne $names.Count -or
                    (Test-Path $shortcut) -or
                    [string][Environment]::GetEnvironmentVariable('Path', 'User') -cne $ownedPath) {
                    throw 'Failed redirected installation modified files, shortcut, or PATH'
                }
                Assert-Registration $custom $false
            } finally {
                [IO.Directory]::Delete($obstruction)
            }
        } finally {
            Move-Item -LiteralPath $retained -Destination $obstruction
        }
        Assert-Installed $custom $false $false
    }

    if ((Run-Setup $guiSetup) -ne 0) { throw 'Custom directory GUI update failed' }
    Assert-Installed $custom $true $false
    if ((Run-Setup $cliSetup "/S /D=$root") -eq 0) { throw 'Second install location was accepted' }
    if (Test-Path $root) { throw 'Second install location created' }
    Assert-Installed $custom $true $false
    if ((Run-Setup $cliSetup) -ne 0) { throw 'Custom directory CLI update failed' }
    Assert-Installed $custom $false $false
    if ((Run-Uninstall $custom) -ne 0) { throw 'Custom directory uninstall failed' }
    Assert-Uninstalled $custom $ownedPath
    if ((Get-FileHash -LiteralPath $otherFile).Hash -ne $otherHash) {
        throw 'Custom root update or removal changed an unrelated file'
    }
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
