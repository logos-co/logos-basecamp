# The unit test programs of Basecamp's Windows package (`win-tests`), one after the other. Each has to be there and to pass. A row that a
# program leaves out, since this account, this computer or this script does not give it what it needs, fails nothing and is counted at
# the end as not run. The program says so in a line that begins with "[LEFT OUT]"; no other line is counted.
# They run in a copy of the package's `bin`, whose libraries they need, so the package stays as it is. One opens a window for a moment: tst_still_starting.
param(
    [Parameter(Mandatory = $true)][string]$BundleDir,
    [Parameter(Mandatory = $true)][string]$TestsDir,
    [string]$WorkDir = "$env:LOCALAPPDATA\logos-basecamp-units-$PID",   # made here, and removed at the end; in a folder of the person's own
    [string]$DiskWithoutLists = "",  # a folder on an exFAT or FAT32 disk, and
    [string]$DiskAtFolder = ""       # the folder at which a disk without a letter comes in, for the rows of tst_launcher_parts that need one
)

$ErrorActionPreference = "Stop"
$programs = @("tst_link_activation", "tst_session_renewal", "tst_own_rules", "tst_own_rules_reader", "tst_known_apps", "tst_late_logosd", "tst_launcher_parts",
    "tst_still_starting", "tst_trusted_dialogs", "tst_form_b_trusted_dialog", "tst_late_stop", "tst_runtime_lane", "tst_store_order", "tst_view_verifier", "tst_thread_end",
    "tst_consent_prompt", "tst_sheet_gate", "tst_workspace_area", "tst_window_parts", "tst_plan_guards")
$more = Get-ChildItem $TestsDir -Filter "tst_*.exe" | Where-Object { $programs -notcontains $_.BaseName }
if ($more) { throw "Not in this script's list: $($more.Name -join ', ')" }

if (Test-Path -LiteralPath $WorkDir) { throw "$WorkDir is there already. Take another -WorkDir, or remove it first." }
New-Item -ItemType Directory $WorkDir | Out-Null
# What the programs make lies in a folder that nobody else can change, whatever TEMP is here: some of them ask for one, as Basecamp
# itself does (G1472, G1480). SYSTEM and Administrators may, as in every folder of a person's.
$me = "*" + [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
& icacls $WorkDir /inheritance:r /grant:r "${me}:(OI)(CI)F" "*S-1-5-18:(OI)(CI)F" "*S-1-5-32-544:(OI)(CI)F" | Out-Null
if ($LASTEXITCODE -ne 0) { throw "$WorkDir cannot be made private: icacls $LASTEXITCODE" }
$tempBefore = $env:TEMP, $env:TMP
$env:TEMP = $env:TMP = (New-Item -ItemType Directory (Join-Path $WorkDir "tmp")).FullName
$failed = @()
$leftOut = @()
try {
    Copy-Item -Recurse (Join-Path $BundleDir "bin") $WorkDir
    $env:QT_QPA_PLATFORM = "offscreen"
    $env:QT_PLUGIN_PATH = Join-Path $BundleDir "lib\qt-6\plugins"   # the copy has `bin` alone
    $env:QML_IMPORT_PATH = Join-Path $BundleDir "lib\qt-6\qml"      # the same; tst_workspace_area and tst_window_parts load small QML files
    $env:BASECAMP_TEST_Q5_STAGE_DIR = Join-Path $TestsDir "view-package\stage"
    $env:BASECAMP_TEST_QT_VIEW_DECL_CBOR = Join-Path $TestsDir "view-package\qt_view_config.decl.cbor"
    $env:LOGOS_TST_DISK_WITHOUT_LISTS = if ($DiskWithoutLists) { $DiskWithoutLists } else { $null }
    $env:LOGOS_TST_DISK_AT_A_FOLDER = if ($DiskAtFolder) { $DiskAtFolder } else { $null }
    foreach ($t in $programs) {
        Copy-Item (Join-Path $TestsDir "$t.exe") (Join-Path $WorkDir "bin")
        Write-Host "--- $t ---"
        Push-Location (Join-Path $WorkDir "bin")
        # A program's own words on its errors are no error of this script's.
        $ErrorActionPreference = "Continue"
        & ".\$t.exe" 2>&1 | ForEach-Object { "$_"; if ("$_" -match '^\[LEFT OUT\] (.*)') { $leftOut += "${t}: $($Matches[1])" } }
        $code = $LASTEXITCODE
        $ErrorActionPreference = "Stop"
        Pop-Location
        Write-Host "$t`: exit $code"
        if ($code -ne 0) { $failed += $t }
    }
} finally {
    $env:TEMP, $env:TMP = $tempBefore
    Remove-Item -Recurse -Force -LiteralPath $WorkDir -ErrorAction SilentlyContinue
}
foreach ($row in $leftOut) { Write-Host "NOT RUN: $row" }
if ($failed) { throw "Failed: $($failed -join ', ')" }
Write-Host "=== $($programs.Count) TEST PROGRAMS PASSED, $($leftOut.Count) ROWS NOT RUN ==="
