# The unit test programs of Basecamp's Windows package (`win-tests`), one after the other. Each has to be there and to pass.
# They run in a copy of the package's `bin`, whose libraries they need, so the package stays as it is. No window is opened.
param(
    [Parameter(Mandatory = $true)][string]$BundleDir,
    [Parameter(Mandatory = $true)][string]$TestsDir,
    [string]$WorkDir = "$env:TEMP\logos-basecamp-units-$PID",   # made here, and removed at the end
    [string]$DiskWithoutLists = ""   # a folder on an exFAT or FAT32 disk, for the rows of tst_launcher_parts that need one
)

$ErrorActionPreference = "Stop"
$programs = @("tst_link_activation", "tst_session_renewal", "tst_own_rules", "tst_own_rules_reader", "tst_known_apps", "tst_launcher_parts",
    "tst_trusted_dialogs", "tst_form_b_trusted_dialog", "tst_store_order", "tst_view_verifier", "tst_thread_end")
$more = Get-ChildItem $TestsDir -Filter "tst_*.exe" | Where-Object { $programs -notcontains $_.BaseName }
if ($more) { throw "Not in this script's list: $($more.Name -join ', ')" }

if (Test-Path -LiteralPath $WorkDir) { throw "$WorkDir is there already. Take another -WorkDir, or remove it first." }
New-Item -ItemType Directory $WorkDir | Out-Null
$failed = @()
try {
    Copy-Item -Recurse (Join-Path $BundleDir "bin") $WorkDir
    Copy-Item (Join-Path $TestsDir "Qt6Test.dll") (Join-Path $WorkDir "bin")   # the package has no use for it
    $env:QT_QPA_PLATFORM = "offscreen"
    $env:QT_PLUGIN_PATH = Join-Path $BundleDir "lib\qt-6\plugins"   # the copy has `bin` alone
    $env:BASECAMP_TEST_Q5_STAGE_DIR = Join-Path $TestsDir "view-package\stage"
    $env:BASECAMP_TEST_QT_VIEW_DECL_CBOR = Join-Path $TestsDir "view-package\qt_view_config.decl.cbor"
    $env:LOGOS_TST_DISK_WITHOUT_LISTS = if ($DiskWithoutLists) { $DiskWithoutLists } else { $null }
    foreach ($t in $programs) {
        Copy-Item (Join-Path $TestsDir "$t.exe") (Join-Path $WorkDir "bin")
        Write-Host "--- $t ---"
        Push-Location (Join-Path $WorkDir "bin")
        # A program's own words on its errors are no error of this script's.
        $ErrorActionPreference = "Continue"
        & ".\$t.exe" 2>&1 | ForEach-Object { "$_" }
        $code = $LASTEXITCODE
        $ErrorActionPreference = "Stop"
        Pop-Location
        Write-Host "$t`: exit $code"
        if ($code -ne 0) { $failed += $t }
    }
} finally {
    Remove-Item -Recurse -Force -LiteralPath $WorkDir -ErrorAction SilentlyContinue
}
if ($failed) { throw "Failed: $($failed -join ', ')" }
Write-Host "=== $($programs.Count) TEST PROGRAMS PASSED ==="
