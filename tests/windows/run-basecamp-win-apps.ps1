# Install, open, share, manage and remove apps in Basecamp on Windows 11: the steps of tests/b1/intents_e2e/intents_e2e.py,
# with the package that the installer put in place. `nix build .#packages.x86_64-windows.win-apps-test` makes the folder that
# this script is in; copy it to the Windows machine.
#
# The test presses the keys of the computer's own keyboard, so somebody has to be logged in, with the screen unlocked, and
# has to leave the computer alone for the ten minutes or so that it takes; after -Minutes it is ended. It may be started from elsewhere, over SSH for example, by
# the same account: then a task of that account runs it on that desktop, and is deleted afterwards.
# The exit code is 0 when every step passed. Only programs of the package are ended.
param(
    [string]$Package = "$env:LOCALAPPDATA\Programs\Logos Basecamp",
    [string]$WorkDir = "$env:USERPROFILE\lcn-apps",   # short: a socket's path has 107 bytes at most
    [int]$Minutes = 25
)

$ErrorActionPreference = "Stop"
$utf8 = New-Object System.Text.UTF8Encoding $false
[Console]::OutputEncoding = $utf8
$Package = (Resolve-Path -LiteralPath $Package).ProviderPath.TrimEnd('\')
if (Test-Path -LiteralPath $WorkDir) { throw "$WorkDir is there already. Take another -WorkDir, or remove it first." }
New-Item -ItemType Directory $WorkDir | Out-Null
$report = Join-Path $WorkDir "report.txt"
$python = Join-Path $PSScriptRoot "python\bin\python3.11.exe"

function Mine {
    @(Get-CimInstance Win32_Process | Where-Object { $_.ExecutablePath -and $_.ExecutablePath.StartsWith("$Package\", "OrdinalIgnoreCase") })
}
if (Mine) { throw "Basecamp runs from $Package already. End it first: the test starts its own." }

# What runs on the desktop: a file of its own, since a task's command line may have 261 characters.
$steps = Join-Path $WorkDir "steps.cmd"
$line = "@`"$python`" -I -u -X utf8 `"$PSScriptRoot\intents_e2e.py`" `"$Package`" `"$PSScriptRoot\catalog`" `"$WorkDir`" > `"$report`" 2>&1"
[IO.File]::WriteAllText($steps, "@chcp 65001 > nul`r`n$line`r`n@echo %ERRORLEVEL%> `"$WorkDir\code.new`"`r`n@move /y `"$WorkDir\code.new`" `"$WorkDir\code`" > nul`r`n", $utf8)

$task = $null
if ([Diagnostics.Process]::GetCurrentProcess().SessionId -eq 0) {
    $me = [Security.Principal.WindowsIdentity]::GetCurrent().Name
    $task = "lcn-apps-test-$PID"   # a name of its own: one that a killed run left does not stand in the way
    $action = New-ScheduledTaskAction -Execute "$env:SystemRoot\System32\cmd.exe" -Argument "/c `"$steps`""
    $as = New-ScheduledTaskPrincipal -UserId $me -LogonType Interactive -RunLevel Limited
    Register-ScheduledTask -TaskName $task -Action $action -Principal $as | Out-Null
    Start-ScheduledTask -TaskName $task
} else {
    Start-Process -FilePath "$env:SystemRoot\System32\cmd.exe" -ArgumentList "/c", "`"$steps`"" -WindowStyle Hidden
}
try {
    $end = (Get-Date).AddMinutes($Minutes)
    while (-not (Test-Path -LiteralPath "$WorkDir\code") -and (Get-Date) -lt $end) {
        Start-Sleep -Seconds 2
        if ($task -and -not (Test-Path -LiteralPath $report) -and (Get-Date) -gt $end.AddMinutes(1 - $Minutes)) {
            throw "nothing started on the desktop: is $me logged in on the computer itself?"
        }
    }
} finally {
    if ($task) { Unregister-ScheduledTask -TaskName $task -Confirm:$false }
    $left = Mine
    foreach ($p in $left) { Stop-Process -Id $p.ProcessId -Force -ErrorAction SilentlyContinue }
}
if (Test-Path -LiteralPath $report) { [IO.File]::ReadAllText($report, $utf8).TrimEnd() }
if ($left) { "left behind: " + (($left | ForEach-Object { $_.Name }) -join ", ") }
$code = if (Test-Path -LiteralPath "$WorkDir\code") { [int](Get-Content -LiteralPath "$WorkDir\code") } else { "not at its end after $Minutes minutes" }
if ($code -eq 0 -and -not $left) { "PASSED"; exit 0 }
"FAILED ($code)"; exit 1
