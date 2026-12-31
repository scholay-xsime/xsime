#requires -Version 5.1
# Types into real windows through the real Windows input stack: a Win32 edit
# control, a rich edit control, a window that knows only the classic messages,
# and a Java window (the key path of IntelliJ IDEA and Android Studio).
#
# Uses the isolated test identity only: its own COM class, its own language
# profile, its own Broker endpoint. For CI machines and throwaway test users;
# it needs administrator rights and sends real keyboard input.
[CmdletBinding()]
param(
    [ValidateSet('x64', 'x86')][string]$Architecture = 'x64',
    [Parameter(Mandatory = $true)][string]$ArtifactDirectory,
    [Parameter(Mandatory = $true)][string]$ReportDirectory,
    [string]$Java,
    # Print what happens without judging it.
    [switch]$Observe
)
Set-StrictMode -Version 3.0
$ErrorActionPreference = 'Stop'
$windowsRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$nativeRoot = Join-Path $windowsRoot 'native'
$artifacts = [IO.Path]::GetFullPath($ArtifactDirectory)
if (Test-Path -LiteralPath $ReportDirectory) { throw 'Use a fresh report directory.' }
$report = (New-Item -ItemType Directory -Path $ReportDirectory).FullName

$service = Join-Path $report 'service'
$shared = Join-Path $report 'shared'
$user = Join-Path $report 'user'
$logs = Join-Path $report 'logs'
$appData = Join-Path $report 'appdata'
New-Item -ItemType Directory -Path $service, $shared, $user, $logs, (Join-Path $appData 'RIMES') | Out-Null
Copy-Item -LiteralPath (Join-Path $artifacts 'RimesHostKeysTsf.dll') -Destination (Join-Path $service 'RimesTsf.dll')
Copy-Item -LiteralPath (Join-Path $artifacts 'RimesRecoveryRegistrar.exe') -Destination $service
Copy-Item -Path (Join-Path $nativeRoot 'testdata/e2e/*') -Destination $shared
Copy-Item -Path (Join-Path $windowsRoot '../../rime-data/opencc') -Destination $shared -Recurse
$utf8 = New-Object Text.UTF8Encoding($false)
[IO.File]::WriteAllText((Join-Path $appData 'RIMES/settings.json'),
    (@{ schema = 'rime_ice'; ascii = $false; chord_enabled = $false } | ConvertTo-Json), $utf8)
$runtime = & (Join-Path $windowsRoot 'scripts/Fetch-RimesLibrime.ps1') -Architecture $Architecture -OutputDirectory (Join-Path $report 'librime')

$registrar = Join-Path $service 'RimesRecoveryRegistrar.exe'
$dll = Join-Path $service 'RimesTsf.dll'
$failures = @()
$ni = [string][char]0x4F60
# step -> what the window must have received, and the text it must hold.
$shift = 'down:SHIFT up:SHIFT'
$expected = [ordered]@{
    'chinese-word' = @($null, $ni)
    'double-left-shift' = @("$shift $shift", '')
    'after-double' = @($null, $ni)
    'double-right-shift' = @("$shift $shift", '')
    'single-left-shift' = @($shift, '')
    'after-single' = @('down:N up:N down:I up:I down:VK32 up:VK32', 'ni ')
    'back-to-chinese' = @($shift, '')
    'after-back' = @($null, $ni)
    'tap-after-pause' = @($shift, '')
    'after-pause' = @('down:N up:N down:I up:I down:VK32 up:VK32', 'ni ')
    'back-after-pause' = @($shift, '')
    'after-shift-letter' = @($null, $ni)
    'long-shift' = @($shift, '')
    'after-long-shift' = @($null, $ni)
    'tap-then-letter-at-once' = @("$shift down:N up:N down:I up:I down:VK32 up:VK32", 'ni ')
    'tap-while-composing' = @($null, 'ni')
}
# Java writes its list between function keys.
$expectedJava = [ordered]@{
    'F6' = @($null, $ni)
    'F7' = @('down:Shift up:Shift down:Shift up:Shift', '')
    'F8' = @($null, $ni)
    'F9' = @('down:Shift up:Shift', '')
    'F11' = @($null, 'ni ')
    'F12' = @($null, $ni)
}
function Get-StepFailures([string]$HostName, [string]$Path, $Steps) {
    $found = @{}
    if (Test-Path -LiteralPath $Path) {
        foreach ($line in Get-Content -LiteralPath $Path -Encoding UTF8) {
            $parts = $line -split ' \| (?:keys|text): ?', 3
            if ($parts.Count -eq 3) { $found[$parts[0]] = @($parts[1].Trim(), $parts[2]) }
        }
    }
    foreach ($step in $Steps.Keys) {
        if (-not $found.ContainsKey($step)) { "${HostName}: $step was not reached"; continue }
        $keys, $text = $Steps[$step]
        if ($null -ne $keys -and $found[$step][0] -cne $keys) { "${HostName}: $step got keys '$($found[$step][0])', not '$keys'" }
        if ($found[$step][1] -cne $text) { "${HostName}: $step left text '$($found[$step][1])', not '$text'" }
    }
}
$broker = $null
$previousAppData = $env:LOCALAPPDATA
& $registrar register --dll $dll | Out-Host
if ($LASTEXITCODE -ne 0) { throw 'The isolated test text service could not be registered.' }
try {
    $env:LOCALAPPDATA = $appData
    $env:RIMES_ALLOW_SESSION_0 = '1'
    $broker = Start-Process -FilePath (Join-Path $artifacts 'RimesE2EBroker.exe') -PassThru -WindowStyle Hidden `
        -ArgumentList @('--full-maintenance-check', '--rime-dll', $runtime.DllPath, '--shared-data-dir', $shared, '--user-data-dir', $user, '--log-dir', $logs) `
        -RedirectStandardOutput (Join-Path $logs 'broker-out.log') -RedirectStandardError (Join-Path $logs 'broker-err.log')
    $broker.Handle | Out-Null
    Start-Sleep -Seconds 3
    if ($broker.HasExited) { throw "The isolated Broker stopped: $($broker.ExitCode)" }

    $probe = Join-Path $artifacts 'RimesHostKeysProbe.exe'
    foreach ($name in @('edit', 'rich', 'classic')) {
        $env:RIMES_HOST_KEY_TRACE = Join-Path $report "$name-callbacks.log"
        $output = Join-Path $report "$name.log"
        $process = Start-Process -FilePath $probe -ArgumentList $name -PassThru -NoNewWindow -RedirectStandardOutput $output
        $process.Handle | Out-Null
        if (-not $process.WaitForExit(60000)) { $process.Kill(); $failures += "$name did not finish" }
        Write-Host "=== $name (exit $($process.ExitCode))"
        Get-Content -LiteralPath $output -Encoding UTF8 | Write-Host
        $failures += @(Get-StepFailures $name $output $expected)
    }
    if ($Java) {
        $env:RIMES_HOST_KEY_TRACE = Join-Path $report 'java-callbacks.log'
        $output = Join-Path $report 'java.log'
        $window = Start-Process -FilePath $Java -PassThru -WindowStyle Hidden `
            -ArgumentList @(('"{0}"' -f (Join-Path $PSScriptRoot 'host-keys/HostKeys.java')), ('"{0}"' -f $output)) `
            -RedirectStandardError (Join-Path $report 'java-err.log')
        $window.Handle | Out-Null
        Remove-Item Env:RIMES_HOST_KEY_TRACE
        $driver = Start-Process -FilePath $probe -ArgumentList @('external', '"RIMES Java host"') -PassThru -NoNewWindow `
            -RedirectStandardOutput (Join-Path $report 'java-driver.log')
        $driver.Handle | Out-Null
        if (-not $driver.WaitForExit(60000)) { $driver.Kill(); $failures += 'java driver did not finish' }
        if (-not $window.WaitForExit(15000)) { $window.Kill(); $failures += 'java did not finish' }
        Write-Host '=== java'
        Get-Content -LiteralPath (Join-Path $report 'java-driver.log') | Write-Host
        if (Test-Path -LiteralPath $output) { Get-Content -LiteralPath $output -Encoding UTF8 | Write-Host }
        $failures += @(Get-StepFailures 'java' $output $expectedJava)
        Get-Content -LiteralPath (Join-Path $report 'java-err.log') | Select-Object -First 20 | Write-Host
    }
    Get-ChildItem -LiteralPath $report -Filter '*-callbacks.log' | ForEach-Object {
        Write-Host "=== $($_.Name)"; Get-Content -LiteralPath $_.FullName -TotalCount 60 | Write-Host }
} finally {
    $env:LOCALAPPDATA = $previousAppData
    if ($null -ne $broker -and -not $broker.HasExited) { Stop-Process -Id $broker.Id -Force }
    & $registrar unregister --dll $dll | Out-Host
    # Only this run's own copies; the reports next to them stay.
    foreach ($path in @($shared, $user, $appData, (Join-Path $report 'librime'))) {
        Remove-Item -LiteralPath $path -Recurse -Force -ErrorAction SilentlyContinue }
}
if ($failures.Count -and -not $Observe) { throw ($failures -join "`n") }
Write-Host "Real window typing: $($failures.Count) differences."
