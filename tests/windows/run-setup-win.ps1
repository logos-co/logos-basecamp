# The setup program on Windows 11, silent: where it installs Basecamp and where it does not (G1480). It wants the output
# `test-installer`, which has a name of its own: "Logos Basecamp Setup Test". So a Basecamp that is installed on the computer keeps its folder,
# its shortcuts and its entry in the list of programs. What this script makes, it removes.
#   - A folder that is not there, directly under C:\ or on a second disk: made, for this account and the system's alone, and Basecamp
#     starts from there.
#   - One that is there and that others can change: nothing is unpacked, its rights stay, exit code 3, the reason in the log.
#   - The usual folder, an update over it, and the uninstaller.
#   - The uninstaller takes the folders above along that the setup program made, and no other one, nor one with something in it.
#   - The uninstaller while one of Basecamp's programs is in use: it waits for a moment, and otherwise removes nothing and names the program.
#     It waits for its shortcut too.
#   - Where Windows does not run the small program of the setup program: the usual folder is taken, another one is not.
param(
    [Parameter(Mandatory = $true)][string]$Setup,
    [string]$SecondDisk = "",        # a disk with NTFS whose new folders every account can change, "V:\" say
    [string]$DiskWithoutLists = ""   # a disk with exFAT or FAT32, "W:\" say
)

$ErrorActionPreference = "Stop"
$name = "Logos Basecamp Setup Test"
$Setup = (Resolve-Path -LiteralPath $Setup).ProviderPath
$usual = Join-Path $env:LOCALAPPDATA "Programs\$name"
$entry = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\$name"
$shortcut = Join-Path ([Environment]::GetFolderPath("Programs")) "$name.lnk"
$traces = $entry, "HKCU:\Software\$name", $shortcut, (Join-Path ([Environment]::GetFolderPath("Desktop")) "$name.lnk")
$work = Join-Path $env:LOCALAPPDATA "lcn-setup-$PID"
$log = Join-Path $env:TEMP "$name setup.log"
$me = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
$script:rows = @()
$script:leftOut = @()

function Need([bool]$holds, [string]$what) { if (-not $holds) { throw $what } }
# What this computer cannot have, or was not given. It fails nothing, and the summary counts it as not run.
function Left-Out([string]$what) { $script:leftOut += $what; Write-Host "[LEFT OUT] $what" }
function Row([string]$title, [scriptblock]$body) {
    Write-Host "== $title"
    $ok = $true
    try { & $body } catch { $ok = $false; Write-Host "   $($_.Exception.Message)" }
    Write-Host $(if ($ok) { "   ok" } else { "   FAILED" })
    $script:rows += @{ name = $title; ok = $ok }
}
function Remove-Folder([string]$path) { if (Test-Path -LiteralPath $path) { Remove-Item -Recurse -Force -LiteralPath $path } }

# The setup program does not say that it is another one: a wrong file here would install over the person's own Basecamp.
Need ((Get-Item -LiteralPath $Setup).VersionInfo.ProductName -eq $name) "$Setup is not the setup program with the name `"$name`""
Need (-not (Test-Path -LiteralPath $usual) -and -not (Test-Path $entry)) "$name is installed here already"

# A job in which one program runs and can start no other: as on a computer that lets nothing run from a temporary folder. Taking the right
# away from TEMP does not do it, since the setup program gives its own folder there rights of its own.
Add-Type -Namespace Lcn -Name Alone -MemberDefinition @'
[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateJobObjectW(IntPtr attributes, string name);
[DllImport("kernel32.dll", SetLastError = true)] static extern bool SetInformationJobObject(IntPtr job, int kind, ref Limits limits, uint size);
[DllImport("kernel32.dll", SetLastError = true)] static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);
[StructLayout(LayoutKind.Sequential)] struct Limits { public long A, B; public uint Flags; public UIntPtr Min, Max; public uint Active; public UIntPtr Affinity; public uint Priority, Class; }
public static bool Put(IntPtr process) {
    IntPtr job = CreateJobObjectW(IntPtr.Zero, null);
    var one = new Limits { Flags = 8, Active = 1 };
    return job != IntPtr.Zero && SetInformationJobObject(job, 2, ref one, (uint)Marshal.SizeOf(one)) && AssignProcessToJobObject(job, process);
}
'@
# Has a file open for a while and lets nobody write to it, beside what this script does.
Add-Type -Namespace Lcn -Name Held -UsingNamespace System.IO, System.Threading.Tasks -MemberDefinition @'
public static Task<bool> For(string path, int ms) {
    var open = File.Open(path, FileMode.Open, FileAccess.Read, FileShare.Read);
    return Task.Run(async () => { await Task.Delay(ms); open.Close(); return true; });
}
'@
# The exit code of a program that ends within `seconds`. Not -Wait: it has no end of its own, and waits for what the program started too,
# as Basecamp's launcher leaves logosd running.
function Ends([int]$seconds, [string]$file, [string]$arguments, [hashtable]$more = @{}, [bool]$alone = $false) {
    $p = Start-Process -FilePath $file -ArgumentList $arguments -PassThru @more
    $handle = $p.Handle   # without it the exit code is not kept
    if ($alone) { Need ([Lcn.Alone]::Put($handle)) "$file could not be kept from starting others" }   # it reads its 70 MB first
    if ($p.WaitForExit($seconds * 1000)) { return $p.ExitCode }
    Stop-Process -Id $p.Id -Force
    throw "$file did not end within $seconds s"
}
function Forget-Log { if (Test-Path -LiteralPath $log) { Remove-Item -LiteralPath $log } }
function Read-Log { if (Test-Path -LiteralPath $log) { [IO.File]::ReadAllText($log, [Text.Encoding]::Unicode).Trim() } else { "" } }
function Run-Setup([string]$to, [bool]$alone = $false) {
    Forget-Log
    # /D is the last one, and without quotation marks, whatever is in it.
    $before = @(Get-ChildItem $env:TEMP -Force -Filter "ns*.tmp" | ForEach-Object Name)
    $code = Ends 300 $Setup $(if ($to) { "/S /D=$to" } else { "/S" }) @{} $alone
    $said = Read-Log
    Write-Host "   exit $code $said"
    $left = @(Get-ChildItem $env:TEMP -Force -Filter "ns*.tmp" | Where-Object { $before -notcontains $_.Name })
    Need (-not $left) "the setup program left $($left.Name -join ', ') in $env:TEMP"
    @{ code = $code; said = $said }
}
function Uninstall([string]$from) {
    Forget-Log
    $null = Ends 60 (Join-Path $from "Uninstall.exe") "/S"
    # It goes on in a copy of itself, and ends with the folder gone or with a word in the log.
    for ($i = 0; $i -lt 120 -and ((Test-Path -LiteralPath $from) -or (Test-Path $entry)) -and -not (Test-Path -LiteralPath $log); $i++) { Start-Sleep -Milliseconds 500 }
    if (Test-Path -LiteralPath $from) {
        Start-Sleep -Milliseconds 500   # until the word is written whole
        $runs = Get-Process | Where-Object { $_.Path -like "$from\*" } | ForEach-Object { "$($_.Name) ($($_.Id))" }
        throw "$from is there after the uninstaller. It said: `"$(Read-Log)`". From there runs: $(if ($runs) { $runs -join ', ' } else { 'nothing' })"
    }
    foreach ($t in $traces) { Need (-not (Test-Path -LiteralPath $t)) "$t is there after the uninstaller" }
}
# Nobody but this account, SYSTEM and Administrators, and nothing from above.
function Is-Closed([string]$path) {
    $list = Get-Acl -LiteralPath $path
    Need $list.AreAccessRulesProtected "$path has rights from above"
    $who = $list.Access | ForEach-Object { $_.IdentityReference.Translate([Security.Principal.SecurityIdentifier]).Value } | Sort-Object -Unique
    Need (($who -join " ") -eq ((@($me, "S-1-5-18", "S-1-5-32-544") | Sort-Object -Unique) -join " ")) "$path is for $($who -join ', ')"
}
function Runs([string]$from) {
    Remove-Folder "$work\p"
    $env:QT_QPA_PLATFORM = "offscreen"
    $ErrorActionPreference = "Continue"
    $code = Ends 120 "$from\bin\LogosBasecamp.exe" "--session-dir `"$work\p\s`" --user-dir `"$work\p\u`"" @{ RedirectStandardError = "$work\err.txt" }
    $modules = & "$from\bin\logosctl.exe" --session-dir "$work\p\s" --json module list 2>&1 | Out-String
    & "$from\bin\logosctl.exe" --session-dir "$work\p\s" daemon stop --wait 2>&1 | Out-Null
    $ErrorActionPreference = "Stop"
    Need ($code -eq 0) "Basecamp did not start from ${from}: $(Get-Content -Raw "$work\err.txt")"
    Need (@(($modules | ConvertFrom-Json).result.modules | Where-Object { $_.instance -eq "shell" -and $_.state -eq "ready" }).Count -eq 1) "the shell is not ready: $modules"
    Write-Host "   Basecamp starts from $from"
}

New-Item -ItemType Directory $work | Out-Null
$disks = @("$env:SystemDrive\") + @($SecondDisk | Where-Object { $_ })
try {
    foreach ($disk in $disks) {
        $top = Join-Path $disk "lcn-setup-$PID"
        if (Test-Path -LiteralPath $top) { throw "$top is there already" }
        try {
            Row "a folder that is not there, on $disk" {
                $end = Run-Setup "$top\Programs\$name\"   # with a backslash at the end, as a person may type it
                Need ($end.code -eq 0) "it did not install"
                foreach ($p in $top, "$top\Programs", "$top\Programs\$name") { Is-Closed $p }
                Runs "$top\Programs\$name"
                Uninstall "$top\Programs\$name"
                Need (-not (Test-Path -LiteralPath $top)) "an empty folder that the setup program made is left"
            }
            Remove-Folder $top
            Row "a folder that is there and open to others, on $disk" {
                New-Item -ItemType Directory "$top\$name" | Out-Null
                $before = (Get-Acl -LiteralPath $top).Sddl + (Get-Acl -LiteralPath "$top\$name").Sddl
                foreach ($to in "$top\$name", "$top\new\$name") {
                    $end = Run-Setup $to
                    Need ($end.code -eq 3 -and $end.said.Contains("able to change $top,")) "it did not refuse"
                }
                Need (@(Get-ChildItem -Recurse -Force -LiteralPath $top).Count -eq 1) "something was made or unpacked"
                Need ((Get-Acl -LiteralPath $top).Sddl + (Get-Acl -LiteralPath "$top\$name").Sddl -eq $before) "the rights are others now"
                Need (-not (Test-Path $entry)) "there is an entry in the list of programs"
            }
        } finally { Remove-Folder $top }
    }
    if ($DiskWithoutLists) {
        Row "a disk without access lists" {
            $end = Run-Setup (Join-Path $DiskWithoutLists "lcn-setup-$PID\$name")
            Need ($end.code -eq 3 -and $end.said.Contains("on a disk that does not keep whose a file is")) "it did not refuse"
            Need (-not (Test-Path -LiteralPath (Join-Path $DiskWithoutLists "lcn-setup-$PID"))) "something was made"
        }
    } else { Left-Out "a disk without access lists: -DiskWithoutLists names none" }
    if (-not $SecondDisk) { Left-Out "a second disk: -SecondDisk names none" }

    Row "the usual folder, and an update over it" {
        foreach ($i in 1, 2) { Need ((Run-Setup "").code -eq 0) "it did not install" }
        Need ((Get-ItemProperty $entry).InstallLocation -eq $usual) "it is not in $usual"
        Runs $usual
        Uninstall $usual
    }
    Row "of the folders above, the uninstaller removes those that the setup program made, while they are empty" {
        New-Item -ItemType Directory "$work\there" | Out-Null
        foreach ($i in 1, 2) { Need ((Run-Setup "$work\there\new, one\more\$name").code -eq 0) "it did not install" }   # and an update
        Uninstall "$work\there\new, one\more\$name"
        Need ((Test-Path -LiteralPath "$work\there") -and -not (Get-ChildItem -Force -LiteralPath "$work\there")) "not `"there`" alone is left"
        Need ((Run-Setup "$work\there\new, one\more\$name").code -eq 0) "it did not install"
        New-Item -ItemType File "$work\there\new, one\mine.txt" | Out-Null
        Uninstall "$work\there\new, one\more\$name"
        Need ((Get-ChildItem -Force -LiteralPath "$work\there\new, one").Name -eq "mine.txt") "not `"mine.txt`" alone is left"
    }
    Row "a program in use for two seconds more: the uninstaller waits" {
        Need ((Run-Setup "").code -eq 0) "it did not install"
        $end = [Lcn.Held]::For("$usual\bin\logosd.exe", 2000)
        Uninstall $usual
        Need ($end.Result) "nobody had it open"
    }
    Row "the shortcut in use for two seconds more, as by the Start menu that reads it: it goes too" {
        Need ((Run-Setup "").code -eq 0) "it did not install"
        $end = [Lcn.Held]::For($shortcut, 2000)
        Uninstall $usual
        Need ($end.Result) "nobody had it open"
    }
    Row "a program in use: the uninstaller names it and removes nothing" {
        Need ((Run-Setup "").code -eq 0) "it did not install"
        $files = @(Get-ChildItem -Recurse -Force -LiteralPath $usual).Count
        foreach ($program in "bin\logosd.exe", "libexec\logos-core\logos-module-host.exe") {
            $held = [IO.File]::Open("$usual\$program", "Open", "Read", "Read")   # as somebody who lets nobody write
            try { $said = try { Uninstall $usual; "" } catch { $_.Exception.Message } } finally { $held.Close() }
            Need $said.Contains("$usual\$program is still in use; nothing was changed.") "it did not name ${program}: $said"
            Need (@(Get-ChildItem -Recurse -Force -LiteralPath $usual).Count -eq $files -and (Test-Path $entry) -and (Test-Path -LiteralPath $shortcut)) "something was removed"
        }
        Uninstall $usual
    }
    Row "without the small program: the usual folder is taken, another one is not" {
        $end = Run-Setup "$work\another\$name" $true
        Need ($end.code -eq 3 -and $end.said.Contains("did not let the setup program look at the rights")) "it did not refuse"
        Need (-not (Test-Path -LiteralPath "$work\another")) "something was made"
        Need ((Run-Setup "" $true).code -eq 0) "it did not install"
        Uninstall $usual
    }
} finally {
    if (Test-Path -LiteralPath "$usual\Uninstall.exe") { Start-Process -FilePath "$usual\Uninstall.exe" -ArgumentList "/S" -Wait }
    foreach ($t in $traces) { Remove-Folder $t }   # after a row that installed and failed: they have the test's own name
    Remove-Folder $work
    if (Test-Path -LiteralPath $log) { Remove-Item -LiteralPath $log }
}

$failed = @($script:rows | Where-Object { -not $_.ok })
Write-Host "$($script:rows.Count - $failed.Count) of $($script:rows.Count) rows passed, $($script:leftOut.Count) not run"
foreach ($r in $script:leftOut) { Write-Host "NOT RUN: $r" }
foreach ($r in $failed) { Write-Host "FAILED: $($r.name)" }
exit $(if ($failed.Count -or -not $script:rows.Count) { 1 } else { 0 })
