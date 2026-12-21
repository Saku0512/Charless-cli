# Run on a clean Windows x64 runner with PowerShell 7.
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$setup = (Resolve-Path "$PSScriptRoot\..\dist\Charless-Setup.exe").Path
$version = $env:CHARLESS_EXPECTED_VERSION
if (!$version) { $version = '0.0.0.0' }
$display = $env:CHARLESS_EXPECTED_CLI_VERSION
if (!$display) {
    $display = if ($env:CHARLESS_RC) { $env:CHARLESS_RC.Substring(1) }
               elseif ($version -eq '0.0.0.0') { '0.0.0-dev' }
               else { $version.Substring(0, $version.Length - 2) }
}
$info = [Diagnostics.FileVersionInfo]::GetVersionInfo($setup)
if ($info.ProductName -cne 'Charless' -or $info.OriginalFilename -cne 'Charless-Setup.exe' -or
    $info.ProductVersion -cne $display -or $info.FileVersion -cne $version -or
    $info.ProductVersionRaw.ToString() -cne $version -or $info.FileVersionRaw.ToString() -cne $version) {
    throw "Unexpected setup metadata for Charless $version ($info)"
}
$checksum = (Get-Content -LiteralPath "$setup.sha256" -Raw).Trim()
$hash = (Get-FileHash -LiteralPath $setup -Algorithm SHA256).Hash
if ($checksum -ne "$hash  Charless-Setup.exe") {
    throw 'Installer SHA-256 verification failed'
}
$dir = "$env:LOCALAPPDATA\Programs\Charless"
if (Test-Path $dir) { throw "Refusing to modify an existing installation" }
$before = [Environment]::GetEnvironmentVariable('Path', 'User')
$work = Join-Path $env:TEMP ("Charless テスト " + [guid]::NewGuid())
New-Item -ItemType Directory $work | Out-Null
Push-Location $work
try {
    # Exercise install.bat against this build, without contacting the previous release.
    # Use a local file URL in a disposable copy. The distributed script has a fixed HTTPS origin.
    $bat = [IO.File]::ReadAllText("$PSScriptRoot\..\install.bat")
    $url = 'https://github.com/Saku0512/Charless-cli/releases/latest/download'
    if (!$bat.Contains($url)) { throw 'Unexpected download URL' }
    $env:CHARLESS_FIXTURE = ([uri]$work).AbsoluteUri
    $bat = $bat.Replace($url, '%CHARLESS_FIXTURE%').Replace("`r`n", "`n").Replace("`n", "`r`n")
    [IO.File]::WriteAllText("$work\install.bat", $bat, [Text.Encoding]::ASCII)
    Copy-Item -LiteralPath $setup -Destination .
    $bad = '0' * 64 + '  Charless-Setup.exe'
    foreach ($invalid in @($bad, 'invalid', "$hash  wrong.exe")) {
        Set-Content 'Charless-Setup.exe.sha256' $invalid -Encoding ascii
        & .\install.bat
        if (!$LASTEXITCODE -or (Test-Path "$dir\63.exe")) { throw 'Invalid checksum accepted' }
    }
    Copy-Item -LiteralPath "$setup.sha256" -Destination . -Force
    & .\install.bat
    if ($LASTEXITCODE -or !(Test-Path "$dir\63.exe")) { throw 'Batch install failed' }
    $run = Start-Process $setup -ArgumentList '/S' -Wait -PassThru
    if ($run.ExitCode) { throw "Reinstall failed with $($run.ExitCode)" }
    $key = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\Charless'
    $installed = Get-ItemPropertyValue -LiteralPath $key -Name DisplayVersion
    if ($installed -cne $display) { throw "Unexpected installed version $installed" }
    $license = [IO.File]::ReadAllText("$dir\LICENSE.txt").Replace("`r`n", "`n")
    if ($license -cne [IO.File]::ReadAllText("$PSScriptRoot\..\LICENSE").Replace("`r`n", "`n")) {
        throw 'Charless license mismatch'
    }
    if (!(Test-Path "$dir\FASM-LICENSE.txt")) { throw 'Missing FASM license' }
    $userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
    if (@($userPath.Split(';') | Where-Object { $_ -eq $dir }).Count -ne 1) { throw 'PATH' }
    # The actual compiler invokes this test assembler in its intermediate
    # directory. A parent with intentionally inherited Everyone access must
    # not expose the staged source or permit an untrusted writer.
    $probeDir = Join-Path $work 'stage-probe'
    New-Item -ItemType Directory $probeDir | Out-Null
    Copy-Item -LiteralPath "$dir\63.exe" -Destination "$probeDir\63.exe"
    Copy-Item -LiteralPath "$PSScriptRoot\..\version-fixtures\stage-probe.exe" -Destination "$probeDir\fasm.exe"
    $access = Get-Acl -LiteralPath $probeDir
    $everyone = [System.Security.Principal.SecurityIdentifier]::new('S-1-1-0')
    $rule = [System.Security.AccessControl.FileSystemAccessRule]::new($everyone, 'FullControl', 'ContainerInherit,ObjectInherit', 'None', 'Allow')
    $access.AddAccessRule($rule)
    Set-Acl -LiteralPath $probeDir -AclObject $access
    [IO.File]::WriteAllText("$probeDir\probe.63", '000200')
    & "$probeDir\63.exe" "$probeDir\probe.63" -o "$probeDir\probe.exe"
    if ($LASTEXITCODE -or [IO.File]::ReadAllText("$probeDir\probe.exe") -cne 'protected-stage') {
        throw 'Compiler intermediate directory or source inherited untrusted permissions'
    }
    if (Get-ChildItem -LiteralPath $probeDir -Force -Filter '.63-*') { throw 'Compiler staging probe left a directory behind' }
    # Explicit extended names may denote literal trailing dots/spaces. Fail
    # closed rather than replace a normalized neighbor. Ordinary DOS spelling
    # must still normalize. Establish both sentinel files if the runner's
    # .NET filesystem APIs can create/address them distinctly.
    $plainAssembly = "$probeDir\literal.s"
    function Invoke-StageOutput($name) {
        # ArgumentList preserves trailing spaces; capture stderr directly to
        # avoid shell formatting of numeric native diagnostics.
        $p = [Diagnostics.Process]::new()
        $p.StartInfo.FileName = "$probeDir\63.exe"
        $p.StartInfo.UseShellExecute = $false
        $p.StartInfo.RedirectStandardError = $true
        foreach ($arg in @('61', "$probeDir\probe.63", '-o', $name)) { $p.StartInfo.ArgumentList.Add($arg) }
        try {
            if (!$p.Start()) { throw 'Assembly stage probe did not start' }
            $pending = $p.StandardError.ReadToEndAsync()
            if (!$p.WaitForExit(10000)) { $p.Kill(); $p.WaitForExit(); throw 'Assembly stage probe timed out' }
            return [pscustomobject]@{ Status = $p.ExitCode; Diagnostic = $pending.Result.Trim() }
        } finally { $p.Dispose() }
    }
    foreach ($suffix in '.', ' ') {
        $literalAssembly = '\\?\' + $plainAssembly + $suffix
        $ordinarySentinel = 'ordinary name sentinel'
        $extendedSentinel = 'extended name sentinel'
        [IO.File]::WriteAllText($plainAssembly, $ordinarySentinel)
        $literalDistinct = $false
        try {
            [IO.File]::WriteAllText($literalAssembly, $extendedSentinel)
            $literalDistinct = [IO.File]::Exists($literalAssembly) -and
                [IO.File]::ReadAllText($literalAssembly) -ceq $extendedSentinel -and
                [IO.File]::ReadAllText($plainAssembly) -ceq $ordinarySentinel
        } catch {
            Write-Host "Runner could not create literal extended name ($suffix): $_"
        }
        if (!$literalDistinct) {
            Write-Host "Runner did not expose distinct literal extended name ($suffix); checking rejection and ordinary sentinel"
            [IO.File]::WriteAllText($plainAssembly, $ordinarySentinel)
        }
        $result = Invoke-StageOutput $literalAssembly
        $status = $result.Status
        $diagnostic = $result.Diagnostic
        if ($status -ne 1 -or $diagnostic -cne '20020000' -or
            [IO.File]::ReadAllText($plainAssembly) -cne $ordinarySentinel -or
            ($literalDistinct -and [IO.File]::ReadAllText($literalAssembly) -cne $extendedSentinel)) {
            throw "Extended output ($suffix) not safely rejected: exit=$status diagnostic=[$diagnostic] distinct=$literalDistinct"
        }
        $result = Invoke-StageOutput ($plainAssembly + $suffix)
        $status = $result.Status
        $diagnostic = $result.Diagnostic
        if ($status -or [IO.File]::ReadAllText($plainAssembly) -ceq $ordinarySentinel -or
            ($literalDistinct -and [IO.File]::ReadAllText($literalAssembly) -cne $extendedSentinel)) {
            throw "Ordinary output ($suffix) did not normalize safely: exit=$status diagnostic=[$diagnostic] distinct=$literalDistinct"
        }
        if ($literalDistinct) { [IO.File]::Delete($literalAssembly) }
    }
    # Redirect the user's destination path after the parent and staged source
    # have been validated, while the assembler waits at a deterministic gate.
    $first = Join-Path $probeDir 'first'
    $second = Join-Path $probeDir 'second'
    $alias = Join-Path $probeDir 'alias'
    New-Item -ItemType Directory $first,$second | Out-Null
    New-Item -ItemType Junction -Path $alias -Target $first | Out-Null
    [IO.File]::WriteAllText("$first\input.63", 'old destination')
    [IO.File]::WriteAllText("$second\input.63", '000200')
    $env:CHARLESS_STAGE_READY = "$probeDir\ready"
    $env:CHARLESS_STAGE_GO = "$probeDir\go"
    $process = [Diagnostics.Process]::new()
    $process.StartInfo.FileName = "$probeDir\63.exe"
    $process.StartInfo.UseShellExecute = $false
    foreach ($arg in @("$second\input.63", '-o', "$alias\input.63")) {
        $process.StartInfo.ArgumentList.Add($arg)
    }
    try {
        if (!$process.Start()) { throw 'Compiler gate did not start' }
        $deadline = [DateTime]::UtcNow.AddSeconds(10)
        while (!(Test-Path -LiteralPath $env:CHARLESS_STAGE_READY) -and !$process.HasExited -and [DateTime]::UtcNow -lt $deadline) { Start-Sleep -Milliseconds 20 }
        if (!(Test-Path -LiteralPath $env:CHARLESS_STAGE_READY)) { throw 'Compiler gate not reached' }
        [IO.Directory]::Delete($alias)
        New-Item -ItemType Junction -Path $alias -Target $second | Out-Null
        [IO.File]::WriteAllText($env:CHARLESS_STAGE_GO, 'go')
        if (!$process.WaitForExit(10000) -or $process.ExitCode -eq 0 -or
            [IO.File]::ReadAllText("$first\input.63") -cne 'old destination' -or
            [IO.File]::ReadAllText("$second\input.63") -cne '000200') {
            throw 'Compiler published to a redirected or replaced destination'
        }
    } finally {
        if (!$process.HasExited) { $process.Kill(); $process.WaitForExit() }
        $process.Dispose()
        Remove-Item Env:CHARLESS_STAGE_READY,Env:CHARLESS_STAGE_GO -ErrorAction SilentlyContinue
        if (Test-Path -LiteralPath $alias) { [IO.Directory]::Delete($alias) }
    }
    # Resolve before the user PATH can shadow Python with the WindowsApps alias.
    $python = (Get-Command 'python.exe' -CommandType Application | Select-Object -First 1).Source
    $env:Path = "$userPath;$env:Path"
    $cc = (Get-Command '63.exe' -CommandType Application).Source
    if ($cc -ne "$dir\63.exe") { throw 'Incorrect compiler path' }
    & $python "$PSScriptRoot\test_check.py" $cc --native
    if ($LASTEXITCODE) { throw 'Syntax check tests failed' }
    & $python "$PSScriptRoot\test_disassemble.py" $cc
    if ($LASTEXITCODE) { throw 'Disassembly tests failed' }
    & $python "$PSScriptRoot\test_repl.py" $cc
    if ($LASTEXITCODE) { throw 'Interactive tests failed' }
    & $python "$PSScriptRoot\test_trace.py" $cc
    if ($LASTEXITCODE) { throw 'Trace debugger tests failed' }
    & $python "$PSScriptRoot\test_acceptance.py" $cc --native
    if ($LASTEXITCODE) { throw 'Cross-environment acceptance vectors failed' }
    & $python "$PSScriptRoot\test_runtime_io.py" $cc --native
    if ($LASTEXITCODE) { throw 'Runtime byte I/O tests failed' }
    & $python "$PSScriptRoot\test_cli_info.py" $cc --native --version $display
    if ($LASTEXITCODE) { throw 'CLI help/version tests failed' }
    & $python "$PSScriptRoot\test_assembly.py" $cc --native
    if ($LASTEXITCODE) { throw 'Assembly command tests failed' }
    & $python "$PSScriptRoot\test_format.py" $cc
    if ($LASTEXITCODE) { throw 'Formatter tests failed' }
    $shortcut = Join-Path ([Environment]::GetFolderPath('Programs')) 'Charless.lnk'
    if (!(Test-Path $shortcut)) { throw 'Start menu shortcut missing' }
    $gui = Start-Process "$dir\Charless.exe" -ArgumentList '--smoke-test' -PassThru
    if (!$gui.WaitForExit(90000)) {
        $gui.Kill()
        throw 'Desktop sample timed out'
    }
    if ($gui.ExitCode -ne 0) { throw "Desktop sample failed with $($gui.ExitCode)" }
    function Invoke-Program($file, $stdinText, $source = $null) {
        # Report CreateProcess errors directly, without shell fallback.
        $process = [System.Diagnostics.Process]::new()
        $process.StartInfo.FileName = (Resolve-Path $file).Path
        # Push-Location changes the PowerShell location, not the .NET process directory.
        $process.StartInfo.WorkingDirectory = $PWD.ProviderPath
        if ($source) {
            $process.StartInfo.ArgumentList.Add('72')
            $process.StartInfo.ArgumentList.Add($source)
        }
        $process.StartInfo.UseShellExecute = $false
        $process.StartInfo.RedirectStandardInput = $true
        $process.StartInfo.RedirectStandardOutput = $true
        try {
            $null = $process.Start()
            if ($stdinText) { $process.StandardInput.WriteLine($stdinText) }
            $process.StandardInput.Close()
            $pending = $process.StandardOutput.ReadToEndAsync()
            if (!$process.WaitForExit(10000) -or $process.ExitCode) {
                throw "Program failed with $($process.ExitCode)"
            }
            return $pending.Result.TrimEnd([char[]]@(13,10))
        } finally { $process.Dispose() }
    }
    Copy-Item "$PSScriptRoot\003.63" '72.63'
    foreach ($mode in 'run', '072', '0x72', '72x') {
        $stdout = & $cc $mode '72.63' 2>err
        if ($LASTEXITCODE -ne 1 -or $null -ne $stdout -or
            (Get-Content err -Raw) -notmatch '^[0-9]{8,}\r?\n\z') {
            throw "Expected a numeric diagnostic for $mode"
        }
    }
    if ((Invoke-Program $cc '' '72.63') -cne '42') { throw 'Numeric VM input' }
    if ((Test-Path '63.out.exe') -or (Test-Path '72.s')) { throw 'Unexpected VM output file' }
    & $cc '72.63'
    if ($LASTEXITCODE -or (Invoke-Program .\63.out.exe '') -cne '42') { throw 'Numeric compiler input' }

    function Test-Program($code, $expected, $stdinText = '') {
        Set-Content '例 1.63' $code -Encoding ascii
        & $cc '例 1.63'
        if ($LASTEXITCODE) { throw "Compile failed for $code" }
        $actual = Invoke-Program .\63.out.exe $stdinText
        if ($actual -cne $expected) { throw "$code produced [$actual]" }
        $direct = Invoke-Program $cc $stdinText '例 1.63'
        if ($direct -cne $actual) { throw "VM produced [$direct] for $code" }
    }
    Test-Program ([IO.File]::ReadAllText("$PSScriptRoot\001.63")) 'Hello, World!'
    Test-Program ([IO.File]::ReadAllText("$PSScriptRoot\002.63")) '2'
    Test-Program ([IO.File]::ReadAllText("$PSScriptRoot\004.63")) '1' '265 265'
    Test-Program ([IO.File]::ReadAllText("$PSScriptRoot\006.63")) '42'
    Test-Program ([IO.File]::ReadAllText("$PSScriptRoot\007.63")) '42' '39 3'
    Test-Program '5002009904294967296200020200' '4294967296'
    $wide = '9' * 1200
    Test-Program ('500200990' + $wide + '200020200') $wide
    Test-Program '1012005002009901200600200020200' ('1' + '0' * 1200) $wide
    Test-Program '101200101200602200020200' '-340282366920938463463374607431768211456' '-18446744073709551616 18446744073709551616'
    Test-Program '101200101200603200020200' '9223372036854775808' '-9223372036854775808 -1'
    Test-Program '101200101200604200020200' '-1' '-340282366920938463463374607431768211457 18446744073709551616'
    Test-Program '101200101200802200020200' '1' '18446744073709551616 0'
    Test-Program '101200702200990262002102005002009901200020200' '1' '18446744073709551616'
    $counters = [IO.File]::ReadAllText("$PSScriptRoot\005.63")
    Test-Program $counters '18446744073709551618' '18446744073709551615 3'
    Test-Program $counters '42' '42 0'
    Test-Program '500200990102005002009909920050120050020099032200600200020200000200' '42'
    Test-Program '50020099010200500200990102008012007012009907420001020026520070020099086200010200266200000200' 'B'
    Test-Program '101200020200' '-12345678901' '-12345678901'
    Test-Program '102200030200' 'ab' '297298'
    Test-Program '102200102200800200020200' '1' '265 265'
    Test-Program '102200102200800200020200' '0' '265 266'
    Test-Program '102200102200800200020200' '0' '265 265266'
    Test-Program '102200102200800200020200' '1' '10 10'
    $heap = [IO.File]::ReadAllText("$PSScriptRoot\003.63")
    Test-Program $heap '42'
    $alloc = '5002009902200 520200 5102009900200'
    $ptr = '5112009900200'
    Test-Program "$alloc $ptr 101200 523200 $ptr 524200 020200 $ptr 521200" $wide $wide
    Test-Program "$alloc $ptr 50020099065200 523200 $ptr 030200 $ptr 521200" 'A'
    function Test-HeapError($prefix, $op, $expected) {
        Set-Content '003.63' ("$prefix" + $op + '200') -Encoding ascii
        & $cc '003.63'
        if ($LASTEXITCODE) { throw "Failed to compile heap test $op" }
        & .\63.out.exe 2>err
        $diagnostic = "$expected$op" + ($prefix.Length + 1)
        if ($LASTEXITCODE -ne 1 -or (Get-Content err) -ne $diagnostic) {
            throw "Expected heap diagnostic $diagnostic"
        }
        & $cc 72 '003.63' 2>err
        if ($LASTEXITCODE -ne 1 -or (Get-Content err) -ne $diagnostic) {
            throw "Expected VM diagnostic $diagnostic"
        }
    }
    Test-HeapError "$alloc $ptr 521200 $ptr $ptr " '800' '5203'
    Test-HeapError '5002009900200'  '520' '5200'
    Test-HeapError "$alloc $ptr 5002009902200 600200 " '524' '5202'
    Test-HeapError "$alloc $ptr 521200 $ptr " '521' '5203'
    Test-HeapError "$alloc $ptr 5002009901200 522200 501200 $ptr " '524' '5203'
    Test-HeapError "$alloc $ptr 5002009901200 600200 " '521' '5204'
    Test-Program '100200040200' 'A' '265'
    & $cc -s '例 1.63'
    if ($LASTEXITCODE) { throw 'Assembly output failed' }
    & $cc '例 1.s' -o '別 名.exe'
    if ($LASTEXITCODE -or (Invoke-Program '.\別 名.exe' '266') -cne 'B') { throw 'Round trip' }
    & $cc '例 1.63' -o '例 1.63' 2>err
    if (!$LASTEXITCODE -or (Get-Content err) -ne '20060000') { throw 'Source overwrite' }
    Set-Content bad.63 '5009901200' -Encoding ascii
    $hash = (Get-FileHash .\63.out.exe).Hash
    & $cc bad.63 2>err
    if (!$LASTEXITCODE -or (Get-Content err) -ne '32005004') { throw 'Syntax diagnostic' }
    if ((Get-FileHash .\63.out.exe).Hash -ne $hash) { throw 'Output overwritten' }
    Set-Content bad.63 '020200' -Encoding ascii
    & $cc bad.63
    if ($LASTEXITCODE) { throw 'Runtime test did not compile' }
    & .\63.out.exe 2>err
    if (!$LASTEXITCODE -or (Get-Content err) -ne '50020201') { throw 'Runtime diagnostic' }
    if (Get-ChildItem -Force -Filter '.63-*') { throw 'Staging directory left behind' }
} finally {
    Pop-Location
    Remove-Item $work -Recurse -Force
    if (Test-Path "$dir\Uninstall.exe") {
        $run = Start-Process "$dir\Uninstall.exe" -ArgumentList '/S' -Wait -PassThru
        if ($run.ExitCode -or (Test-Path "$dir\63.exe") -or (Test-Path "$dir\LICENSE.txt")) { throw 'Uninstall failed' }
        if ((Test-Path "$dir\Charless.exe") -or ($shortcut -and (Test-Path $shortcut))) { throw 'GUI left behind' }
    }
    if ([string][Environment]::GetEnvironmentVariable('Path', 'User') -ne [string]$before) { throw 'PATH changed' }
}
exit 0
