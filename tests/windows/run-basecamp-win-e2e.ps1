# Native Windows 11 Form B `"ui"` group E2E, P6-C6, O11, and NSIS smoke test [WS6-4].
param(
    [Parameter(Mandatory = $true)][string]$BundleDir,
    [string]$TestsDir = "",
    [string]$InstallerExe = "",
    [string]$WorkDir = "$env:TEMP\logos-basecamp-ws64-e2e"
)

$ErrorActionPreference = "Stop"

$binDir = Join-Path $BundleDir "bin"
$launcher = Join-Path $binDir "LogosBasecamp.exe"
$logosctl = Join-Path $binDir "logosctl.exe"
$sess = Join-Path $WorkDir "sess"
$user = Join-Path $WorkDir "user"

# Clean any leftover daemon/processes from prior run
if (Test-Path (Join-Path $sess "run\logosctl.sock")) {
    & $logosctl --session-dir $sess daemon stop --wait 2>&1 | Out-Null
    Start-Sleep -Seconds 1
}
Get-Process -ErrorAction SilentlyContinue | Where-Object {
    $_.ProcessName -match "^(LogosBasecamp|logosd|lcn-qt-host|logos-module-host)$"
} | Stop-Process -Force -ErrorAction SilentlyContinue
Remove-Item -Recurse -Force $WorkDir -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $sess, $user | Out-Null

# 1. Cross-compiled Windows unit tests (P6-C6 peer SID + stdin pipe, O11 dialog, Form B quit wire)
if ($TestsDir -ne "") {
    Write-Host "=== 1. Native Windows B1 unit tests (P6-C6, O11, Form B) ==="
    foreach ($t in @("tst_link_activation.exe", "tst_trusted_dialogs.exe", "tst_form_b_trusted_dialog.exe")) {
        $srcExe = Join-Path $TestsDir $t
        if (-not (Test-Path $srcExe)) { throw "Missing test binary: $srcExe" }
        $dstExe = Join-Path $binDir $t
        Copy-Item -Force $srcExe $dstExe
        Write-Host "--- Running $t ---"
        $env:QT_QPA_PLATFORM = "offscreen"
        & $dstExe
        if ($LASTEXITCODE -ne 0) { throw "$t failed with exit code $LASTEXITCODE" }
    }
}

# 2. Live Windows Form B "ui" group launch via LogosBasecamp.exe
Write-Host "=== 2. Launch LogosBasecamp.exe (Windows Form B ui group) ==="
$env:QT_QPA_PLATFORM = "offscreen"
$p = Start-Process -FilePath $launcher -ArgumentList "--session-dir", $sess, "--user-dir", $user, "--dev-trust" -PassThru
if (-not $p.WaitForExit(30000)) { throw "LogosBasecamp.exe did not exit within 30s" }
Write-Host "Launcher exit=$($p.ExitCode)"
if ($p.ExitCode -ne 0) { throw "LogosBasecamp.exe failed with exit code $($p.ExitCode)" }

Write-Host "=== 3. logosctl status ==="
$st = & $logosctl --session-dir $sess status | Out-String
Write-Host $st
if ($LASTEXITCODE -ne 0) { throw "logosctl status failed" }
if ($st -notmatch '"failed":\[\]') { throw "Daemon reported failed instances: $st" }

Write-Host "=== 4. logosctl group ls ui ==="
$grp = & $logosctl --session-dir $sess group ls ui | Out-String
Write-Host $grp
if ($LASTEXITCODE -ne 0) { throw "logosctl group ls ui failed" }
if ($grp -notmatch '"host_alive":true') { throw "ui group host_alive is not true: $grp" }

Write-Host "=== 5. Verify B1-C1 least privilege (ungranted shell_status returns NOT_AUTHORISED) ==="
$unauth = & $logosctl --session-dir $sess call basecamp_shell shell_status | Out-String
Write-Host $unauth
if ($LASTEXITCODE -eq 0 -or $unauth -notmatch "NOT_AUTHORISED") {
    throw "Expected B1-C1 NOT_AUTHORISED for ungranted shell_status, got: $unauth"
}

Write-Host "=== 6. Secondary-launch open_link via LogosBasecamp.exe (P6-C6 stdin pipe + AF_UNIX SID auth) ==="
$p2 = Start-Process -FilePath $launcher -ArgumentList "--session-dir", $sess, "--user-dir", $user, "--dev-trust", "basecamp://app/settings" -PassThru
if (-not $p2.WaitForExit(15000)) { throw "Secondary LogosBasecamp.exe did not exit within 15s" }
Write-Host "Secondary launch exit=$($p2.ExitCode)"
if ($p2.ExitCode -ne 0) { throw "Secondary launch open_link failed with exit code $($p2.ExitCode)" }

Write-Host "=== 7. Verify open_link & wait_window in logosd.log ==="
$logPath = Join-Path $sess "logs\logosd.log"
Get-Content $logPath | Select-String -Pattern "open_link|wait_window|start_module shell" | ForEach-Object { Write-Host $_.Line }
if (-not (Select-String -Path $logPath -Pattern "call basecamp_shell\.open_link.*exit 0" -Quiet)) {
    throw "Expected open_link exit 0 in logosd.log"
}

Write-Host "=== 8. Clean managed quit via logosctl daemon stop --wait ==="
& $logosctl --session-dir $sess daemon stop --wait | Out-String | Write-Host
if ($LASTEXITCODE -ne 0) { throw "logosctl daemon stop failed" }
Start-Sleep -Seconds 2

$rem = Get-Process -ErrorAction SilentlyContinue | Where-Object {
    $_.ProcessName -match "^(LogosBasecamp|logosd|lcn-qt-host|logos-module-host)$"
}
if ($rem) {
    $rem | Format-Table Id, ProcessName
    $rem | Stop-Process -Force
    throw "Orphan processes remained after daemon stop!"
}
Write-Host "ZERO ORPHAN PROCESSES AFTER STOP!"

# 9. NSIS silent install & uninstall smoke
if ($InstallerExe -ne "") {
    Write-Host "=== 9. NSIS silent install & uninstall smoke ==="
    $nsisDir = Join-Path $WorkDir "nsis-smoke"
    Remove-Item -Recurse -Force $nsisDir -ErrorAction SilentlyContinue
    $inst = Start-Process -FilePath $InstallerExe -ArgumentList "/S", "/D=$nsisDir" -PassThru
    if (-not $inst.WaitForExit(120000)) { throw "NSIS install timed out" }
    Write-Host "NSIS install exit=$($inst.ExitCode)"
    if ($inst.ExitCode -ne 0) { throw "NSIS install failed with $($inst.ExitCode)" }
    foreach ($req in @(
        "bin\LogosBasecamp.exe",
        "bin\lcn-qt-host.exe",
        "bin\logosd.exe",
        "bin\logosctl.exe",
        "bin\trusted-native.list",
        "bin\embedder-module",
        "lib\logos-core\libbasecamp_shell.dll",
        "plugins\main_ui\main_ui.dll",
        "libexec\lcn-qt-host\lcn_qml_adapter.dll",
        "libexec\logos-core\logos-module-host.exe",
        "Uninstall.exe"
    )) {
        if (-not (Test-Path (Join-Path $nsisDir $req))) { throw "Missing NSIS installed file: $req" }
    }
    Write-Host "NSIS installed layout verified!"
    $uninst = Start-Process -FilePath (Join-Path $nsisDir "Uninstall.exe") -ArgumentList "/S" -PassThru
    if (-not $uninst.WaitForExit(60000)) { throw "NSIS uninstall timed out" }
    Start-Sleep -Seconds 3
    Write-Host "NSIS uninstall exit=$($uninst.ExitCode)"
    if (Test-Path (Join-Path $nsisDir "bin\LogosBasecamp.exe")) {
        throw "NSIS uninstall left bin\LogosBasecamp.exe behind!"
    }
    Write-Host "NSIS uninstall verified clean!"
}

Write-Host "=== ALL NATIVE WINDOWS 11 E2E CHECKS PASSED ==="
