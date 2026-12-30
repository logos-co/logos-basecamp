# The launcher on Windows 11, with a package as `bin-bundle-dir` makes it:
#   - Basecamp starts for a person whose folder has a space, an accent or letters that the system's code page has not
#     (G1464): with the folders as arguments and, as by a click, from the environment. The launcher does so without the
#     manifest of its code page too, which Windows before 1903 does not know.
#   - A file that another program holds for a moment stops no start, one that it goes on holding does, with the reason.
#   - A start waits as long as its logosd gets on, a second one with a link too, and ends one that hangs. Starts at the same
#     time make a new session once.
#   - The X hides the window and Basecamp goes on, in windows of Windows' own; a start brings the window back, and so does what the
#     Explorer says to a program about its icon beside the clock (G1483).
#   - An error that nothing expected is told, in the session's log too.
#   - A package without the built-in apps' view libraries: the launcher makes them in the session, and the apps run.
#   - A package, a session or data in a folder that other accounts can change: Basecamp does not start and says which folder
#     that is and what helps (G1480). Copies of the package are made for it, in a new folder directly under C:\ too.
# Every row is tried; the exit code is 1 when any failed. Only programs of BundleDir and of those copies are ended.
param(
    [Parameter(Mandatory = $true)][string]$BundleDir,
    [string]$WorkDir = "$env:USERPROFILE\lcn-launcher",   # short: a socket's path has 107 bytes at most
    [string]$Only = "",                                   # rows whose name matches
    [string]$SecondDisk = "",                             # a disk with NTFS whose new folders every account can change, "V:\" say
    [string]$DiskWithoutLists = "",                       # a disk with exFAT or FAT32, "W:\" say
    [switch]$ManifestsBeside                              # for programs that have none in them: see the ucrt-gate
)

$ErrorActionPreference = "Stop"
$utf8 = New-Object System.Text.UTF8Encoding $false
[Console]::OutputEncoding = $utf8
$BundleDir = (Resolve-Path -LiteralPath $BundleDir).ProviderPath.TrimEnd('\')
$bin = Join-Path $BundleDir "bin"
$launcher = Join-Path $bin "LogosBasecamp.exe"
$bare = Join-Path $bin "LogosBasecamp-no-manifest.exe"
$logosctl = Join-Path $bin "logosctl.exe"
$script:rows = @()
$script:leftOut = @()

Add-Type -Namespace Lcn -Name Resources -MemberDefinition @'
[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] public static extern IntPtr BeginUpdateResourceW(string file, bool deleteAll);
[DllImport("kernel32.dll", SetLastError = true)] public static extern bool UpdateResourceW(IntPtr update, IntPtr type, IntPtr name, ushort language, byte[] data, uint size);
[DllImport("kernel32.dll", SetLastError = true)] public static extern bool EndUpdateResourceW(IntPtr update, bool discard);
[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] public static extern IntPtr LoadLibraryExW(string file, IntPtr none, uint flags);
[DllImport("kernel32.dll", SetLastError = true)] public static extern IntPtr FindResourceW(IntPtr module, IntPtr name, IntPtr type);
[DllImport("kernel32.dll")] public static extern bool FreeLibrary(IntPtr module);
'@
Add-Type -Namespace Lcn -Name Stand -MemberDefinition @'
[DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr process);
[DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr process);
'@
Add-Type -Namespace Lcn -Name Windows -MemberDefinition @'
delegate bool Each(IntPtr window, IntPtr none);
[DllImport("user32.dll")] static extern bool EnumWindows(Each each, IntPtr none);
[DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetWindowTextW(IntPtr window, System.Text.StringBuilder text, int size);
[DllImport("user32.dll")] static extern int GetWindowLongW(IntPtr window, int index);
[DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr window, uint message, IntPtr w, IntPtr l);
[DllImport("user32.dll")] static extern IntPtr SendMessageTimeoutW(IntPtr window, uint message, IntPtr w, IntPtr l, uint flags, uint ms, out IntPtr answer);
// By its own mark. IsWindowVisible says no to every window of a desktop that nobody sees.
public static bool IsShown(IntPtr window) { return (GetWindowLongW(window, -16) & 0x10000000) != 0; }
// The window of this process with that title, hidden or not.
public static IntPtr Of(uint process, string title) {
    IntPtr found = IntPtr.Zero;
    EnumWindows((window, none) => {
        uint owner; GetWindowThreadProcessId(window, out owner);
        var text = new System.Text.StringBuilder(256); GetWindowTextW(window, text, 256);
        if (owner == process && text.ToString() == title) found = window;
        return found == IntPtr.Zero;
    }, IntPtr.Zero);
    return found;
}
public static bool Say(IntPtr window, uint message, int w, long l) {
    IntPtr answer; return SendMessageTimeoutW(window, message, (IntPtr)w, (IntPtr)l, 2, 5000, out answer) != IntPtr.Zero;
}
'@
Add-Type -Namespace Lcn -Name Rights -MemberDefinition @'
[StructLayout(LayoutKind.Sequential, Pack = 4)] public struct One { public uint Count; public long Luid; public uint Attributes; }
[DllImport("kernel32.dll")] static extern IntPtr GetCurrentProcess();
[DllImport("advapi32.dll", SetLastError = true)] static extern bool OpenProcessToken(IntPtr process, uint access, out IntPtr token);
[DllImport("advapi32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern bool LookupPrivilegeValueW(string system, string name, out long luid);
[DllImport("advapi32.dll", SetLastError = true)] static extern bool AdjustTokenPrivileges(IntPtr token, bool all, ref One change, uint size, IntPtr before, IntPtr needed);
public static bool GiveUp(string name) {
    IntPtr token; var one = new One { Count = 1, Attributes = 4 };
    return OpenProcessToken(GetCurrentProcess(), 0x28, out token) && LookupPrivilegeValueW(null, name, out one.Luid)
        && AdjustTokenPrivileges(token, false, ref one, 0, IntPtr.Zero, IntPtr.Zero);
}
'@
# Over SSH an administrator may read everything, for a backup. No person who clicks an icon has that right. It goes for
# this process and those that it starts.
if (-not [Lcn.Rights]::GiveUp("SeBackupPrivilege")) { throw "the right to read everything cannot be given up" }

function Has-Manifest([string]$exe) {
    $module = [Lcn.Resources]::LoadLibraryExW($exe, [IntPtr]::Zero, 2)   # as data
    if ($module -eq [IntPtr]::Zero) { throw "cannot read $exe" }
    try { return [Lcn.Resources]::FindResourceW($module, [IntPtr]1, [IntPtr]24) -ne [IntPtr]::Zero }
    finally { [void][Lcn.Resources]::FreeLibrary($module) }
}

$script:packages = @($BundleDir)   # and the copies of it, as they are made
function Mine {
    @(Get-CimInstance Win32_Process | Where-Object { $p = $_.ExecutablePath; $p -and @($script:packages | Where-Object { $p.StartsWith("$_\", "OrdinalIgnoreCase") }).Count })
}

# A program of the package, with these variables beside the ones that are there. Its arguments go over in wide form.
function Begin([string]$exe, [string[]]$arguments, [hashtable]$more = @{}) {
    $info = New-Object Diagnostics.ProcessStartInfo
    $info.FileName = $exe
    $info.Arguments = ($arguments | ForEach-Object { '"' + $_ + '"' }) -join ' '
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.StandardOutputEncoding = $utf8
    $info.StandardErrorEncoding = $utf8
    $info.EnvironmentVariables["QT_QPA_PLATFORM"] = "offscreen"   # and so no window with the launcher's message
    foreach ($k in $more.Keys) { $info.EnvironmentVariables[$k] = $more[$k] }
    $p = [Diagnostics.Process]::Start($info)
    @{ process = $p; out = $p.StandardOutput.ReadToEndAsync(); err = $p.StandardError.ReadToEndAsync(); clock = [Diagnostics.Stopwatch]::StartNew() }
}

function Finish($run, [int]$seconds = 90) {
    if (-not $run.process.WaitForExit($seconds * 1000)) { $run.process.Kill(); throw "no end within $seconds s" }
    $took = $run.clock.Elapsed.TotalSeconds
    # logosd is detached and has the launcher's pipes no more; the wait is bounded all the same.
    [void]$run.out.Wait(5000); [void]$run.err.Wait(5000)
    $text = (@($run.out, $run.err) | Where-Object { $_.IsCompleted } | ForEach-Object { $_.Result }) -join "`n"
    @{ code = $run.process.ExitCode; text = $text.Trim(); seconds = $took }
}

function Need([bool]$holds, [string]$what) { if (-not $holds) { throw $what } }

# What this computer cannot have, or was not given. It fails nothing, and the summary counts it as not run.
function Left-Out([string]$what) { $script:leftOut += $what; Write-Host "[LEFT OUT] $what" }
function Row([string]$name, [scriptblock]$body) {
    if ($Only -ne "" -and $name -notmatch $Only) { return }
    Write-Host "== $name"
    $ok = $true
    try { & $body } catch { $ok = $false; Write-Host "   $($_.Exception.Message)" }
    foreach ($p in Mine) {
        $ok = $false
        Write-Host "   left over: $($p.ProcessId) $($p.Name)"
        Stop-Process -Id $p.ProcessId -Force -ErrorAction SilentlyContinue
    }
    Write-Host $(if ($ok) { "   ok" } else { "   FAILED" })
    $script:rows += @{ name = $name; ok = $ok }
}

function New-Folder([string]$path) {
    if (Test-Path -LiteralPath $path) { Remove-Item -Recurse -Force -LiteralPath $path }
    New-Item -ItemType Directory -Force $path | Out-Null
}

# A whole start and stop: every module that starts by itself is ready.
function Starts([string]$exe, [string]$session, [string[]]$arguments, [hashtable]$more = @{}) {
    $start = Finish (Begin $exe $arguments $more)
    Need ($start.code -eq 0) ("the launcher ended with 0x{0:X8}: {1}" -f $start.code, $start.text)
    $list = Finish (Begin $logosctl @("--session-dir", $session, "--json", "module", "list"))
    Need ($list.code -eq 0) "logosctl module list: $($list.text)"
    $modules = ($list.text | ConvertFrom-Json).result.modules
    $states = ($modules | ForEach-Object { "$($_.instance) $($_.state) $($_.failure) $($_.reason)".Trim() }) -join "; "
    Need (@($modules | Where-Object { $_.instance -eq "shell" -and $_.state -eq "ready" }).Count -eq 1) "the shell is not ready: $states"
    Need (@($modules | Where-Object { $_.state -eq "error" }).Count -eq 0) "a module failed: $states"
    Write-Host "   $(@($modules | Where-Object { $_.state -eq 'ready' }).Count) of $(@($modules).Count) modules ready"
    $stop = Finish (Begin $logosctl @("--session-dir", $session, "daemon", "stop", "--wait"))
    Need ($stop.code -eq 0) "logosctl daemon stop: $($stop.text)"
    for ($i = 0; $i -lt 20 -and (Mine).Count; $i++) { Start-Sleep -Milliseconds 250 }
}

Need ((Mine).Count -eq 0) "programs of $BundleDir run already"
New-Folder $WorkDir
$beside = @()
try {
    if ($ManifestsBeside) {
        foreach ($exe in Get-ChildItem -LiteralPath $BundleDir -Recurse -Filter *.exe) {
            if (Has-Manifest $exe.FullName) { continue }
            $file = "$($exe.FullName).manifest"
            [IO.File]::WriteAllText($file, "<?xml version='1.0' encoding='UTF-8' standalone='yes'?><assembly xmlns='urn:schemas-microsoft-com:asm.v1' manifestVersion='1.0'><application xmlns='urn:schemas-microsoft-com:asm.v3'><windowsSettings><activeCodePage xmlns='http://schemas.microsoft.com/SMI/2019/WindowsSettings'>UTF-8</activeCodePage></windowsSettings></application></assembly>", $utf8)
            $exe.LastWriteTime = Get-Date   # Windows remembers by it that there was none
            $beside += $file
            Write-Host "a manifest beside $($exe.Name)"
        }
    }
    Copy-Item -LiteralPath $launcher $bare
    $update = [Lcn.Resources]::BeginUpdateResourceW($bare, $false)
    [void][Lcn.Resources]::UpdateResourceW($update, [IntPtr]24, [IntPtr]1, 1033, $null, 0)
    [void][Lcn.Resources]::EndUpdateResourceW($update, $false)
    Need ((Has-Manifest $launcher) -and -not (Has-Manifest $bare)) "the manifest was not taken out of the launcher's copy"

    $folders = [ordered]@{
        plain    = "plain"
        space    = "Jose Nunez"
        accent   = "Jos$([char]0xE9) N$([char]0xFA)$([char]0xF1)ez"
        cyrillic = -join ([char[]](0x414, 0x430, 0x440, 0x44C, 0x44F))
    }
    foreach ($exe in $launcher, $bare) {
        foreach ($kind in $folders.Keys) {
            $with = if ($exe -eq $bare) { "without the launcher's manifest" } else { "as packaged" }
            Row "$kind, arguments, $with" {
                $base = Join-Path $WorkDir $folders[$kind]
                New-Folder $base
                Starts $exe "$base\s" @("--session-dir", "$base\s", "--user-dir", "$base\u")
            }
            Row "$kind, as by a click, $with" {
                $base = Join-Path $WorkDir $folders[$kind]
                New-Folder $base
                Starts $exe "$base\lcn-bc\s" @() @{ LOCALAPPDATA = $base }
                Need (Test-Path -LiteralPath "$base\LogosBasecamp") "the person's folder is elsewhere"
            }
        }
    }

    $base = Join-Path $WorkDir "held"
    $config = @("--config-only", "--session-dir", "$base\s", "--user-dir", "$base\u")
    $file = "$base\s\daemon-config.cbor"
    function Held([scriptblock]$while) {
        New-Folder $base
        $first = Finish (Begin $launcher $config)
        Need ($first.code -eq 0) "the file could not be written at all: $($first.text)"
        $before = (Get-Item -LiteralPath $file).LastWriteTimeUtc
        $holder = [IO.File]::Open($file, "Open", "Read", "None")   # shares it with nobody
        try { $run = Begin $launcher $config; $end = & $while $run $holder } finally { $holder.Dispose() }
        Need (@(Get-ChildItem -LiteralPath "$base\s" -Filter *.tmp.*).Count -eq 0) "the new file lies beside"
        $end.replaced = (Get-Item -LiteralPath $file).LastWriteTimeUtc -ne $before
        Write-Host ("   exit {0} after {1:N2} s: {2}" -f $end.code, $end.seconds, $end.text)
        $end
    }
    Row "a file that another program holds for a second" {
        $end = Held { param($run, $holder) Start-Sleep -Seconds 1; $holder.Dispose(); Finish $run 20 }
        Need ($end.code -eq 0 -and $end.replaced) "it did not go on"
        Need ($end.seconds -gt 0.9) "it was not held"
    }
    Row "a file that another program goes on holding" {
        $end = Held { param($run, $holder) Finish $run 20 }
        Need ($end.code -eq 1 -and -not $end.replaced) "it did not stop"
        Need ($end.seconds -gt 1.9 -and $end.seconds -lt 4) "it did not wait for about two seconds"
        Need ($end.text.Contains("$file could not be replaced: another program has it open")) "the reason is not told"
    }

    # logosd stands still in these rows, as one that writes to a slow disk does for whoever asks it. A file that changes in the
    # session's folder is a step to the launcher.
    function Logosd-Stands($run) {
        for ($i = 0; $i -lt 400; $i++) {
            $d = @(Mine | Where-Object { $_.Name -eq "logosd.exe" })
            if ($d.Count) { $p = Get-Process -Id $d[0].ProcessId; Need ([Lcn.Stand]::NtSuspendProcess($p.Handle) -eq 0) "logosd cannot be stopped"; return $p }
            Need (-not $run.process.HasExited) "the start is over already"
            Start-Sleep -Milliseconds 25
        }
        throw "no logosd"
    }
    Row "a logosd that takes longer than the limit and gets on: a start waits, and a second one with a link" {
        $base = Join-Path $WorkDir "waits"
        New-Folder $base
        $arguments = @("--session-dir", "$base\s", "--user-dir", "$base\u")
        Starts $launcher "$base\s" $arguments
        $first = Begin $launcher ($arguments + @("--timeout-ms", "5000"))
        $logosd = Logosd-Stands $first
        try {
            $second = Begin $launcher ($arguments + @("--timeout-ms", "5000", "basecamp://app/package_manager_ui"))
            for ($i = 0; $i -lt 48; $i++) {
                [IO.File]::WriteAllText("$base\s\a-step", "$i")
                Start-Sleep -Milliseconds 250
                foreach ($run in $first, $second) { if ($run.process.HasExited) { throw "it did not wait: $((Finish $run).text)" } }
            }
        } finally { [void][Lcn.Stand]::NtResumeProcess($logosd.Handle) }
        foreach ($run in $first, $second) {
            $end = Finish $run
            Need ($end.code -eq 0) "exit $($end.code): $($end.text)"
        }
        Need (@(Mine | Where-Object { $_.Name -eq "logosd.exe" }).Count -eq 1) "there is not one logosd"
        $stop = Finish (Begin $logosctl @("--session-dir", "$base\s", "daemon", "stop", "--wait"))
        Need ($stop.code -eq 0) "logosctl daemon stop: $($stop.text)"
        for ($i = 0; $i -lt 20 -and (Mine).Count; $i++) { Start-Sleep -Milliseconds 250 }
    }
    Row "a logosd that hangs: the start ends it, and says so" {
        $base = Join-Path $WorkDir "hangs"
        New-Folder $base
        $arguments = @("--session-dir", "$base\s", "--user-dir", "$base\u")
        Starts $launcher "$base\s" $arguments
        $run = Begin $launcher ($arguments + @("--timeout-ms", "5000"))
        [void](Logosd-Stands $run)
        $end = Finish $run
        Write-Host ("   exit {0} after {1:N1} s: {2}" -f $end.code, $end.seconds, $end.text)
        Need ($end.code -eq 1 -and $end.text.Contains("has taken no step for 5 s")) "it did not say so"
        for ($i = 0; $i -lt 20 -and (Mine).Count; $i++) { Start-Sleep -Milliseconds 250 }
        Need ((Mine).Count -eq 0) "it left something"
        Starts $launcher "$base\s" $arguments
    }
    Row "a window's program that hangs: a start with a link comes to an end and says so, and the session goes on" {
        $base = Join-Path $WorkDir "still"
        New-Folder $base
        $arguments = @("--session-dir", "$base\s", "--user-dir", "$base\u")
        $up = Finish (Begin $launcher $arguments)
        Need ($up.code -eq 0) "exit $($up.code): $($up.text)"
        $hosts = @(Mine | Where-Object { $_.Name -eq "lcn-qt-host.exe" } | ForEach-Object { Get-Process -Id $_.ProcessId })
        Need ($hosts.Count -gt 0) "no program has the window"
        foreach ($p in $hosts) { Need ([Lcn.Stand]::NtSuspendProcess($p.Handle) -eq 0) "it cannot be stopped" }
        try { $end = Finish (Begin $launcher ($arguments + @("--timeout-ms", "20000", "basecamp://app/package_manager_ui"))) 35 }   # once that time, not twice
        finally { foreach ($p in $hosts) { [void][Lcn.Stand]::NtResumeProcess($p.Handle) } }
        Write-Host ("   exit {0} after {1:N1} s: {2}" -f $end.code, $end.seconds, $end.text)
        Need ($end.code -eq 1 -and $end.text.Contains("wait_window got no answer")) "it did not say so"
        $again = Finish (Begin $launcher ($arguments + @("basecamp://app/package_manager_ui")))
        Need ($again.code -eq 0) "then: exit $($again.code): $($again.text)"
        $stop = Finish (Begin $logosctl @("--session-dir", "$base\s", "daemon", "stop", "--wait"))
        Need ($stop.code -eq 0) "logosctl daemon stop: $($stop.text)"
        for ($i = 0; $i -lt 20 -and (Mine).Count; $i++) { Start-Sleep -Milliseconds 250 }
    }
    # Windows' own windows here. Over SSH they are on a desktop that nobody sees, and it has them all the same.
    Row "the X hides the window and Basecamp goes on, a start brings it back, a crash does not, and the end of the computer's session ends it" {
        $base = Join-Path $WorkDir "x"
        New-Folder $base
        $arguments = @("--session-dir", "$base\s", "--user-dir", "$base\u")
        function Host-Now { @(Mine | Where-Object { $_.Name -eq "lcn-qt-host.exe" } | ForEach-Object { $_.ProcessId }) }
        function Window-Now([string]$title = "Logos Basecamp") { foreach ($id in Host-Now) { $w = [Lcn.Windows]::Of($id, $title); if ($w -ne [IntPtr]::Zero) { return $w } }; [IntPtr]::Zero }
        function The-X([IntPtr]$window) { Need ([Lcn.Windows]::PostMessageW($window, 0x10, [IntPtr]::Zero, [IntPtr]::Zero)) "the window takes no message" }   # WM_CLOSE
        function Shown { $w = Window-Now; $w -ne [IntPtr]::Zero -and [Lcn.Windows]::IsShown($w) }
        function Within([int]$seconds, [string]$what, [scriptblock]$look) {
            for ($i = 0; $i -lt 4 * $seconds; $i++) { if (& $look) { return }; Start-Sleep -Milliseconds 250 }
            throw "not in $seconds s: $what"
        }
        function Start-It { $end = Finish (Begin $launcher $arguments @{ QT_QPA_PLATFORM = "windows" }); Need ($end.code -eq 0) "exit $($end.code): $($end.text)" }
        function Press-X {
            $before = Host-Now
            The-X (Window-Now)
            if (-not (Test-Path -LiteralPath "$base\u\window.ini")) {
                $title = "Logos Basecamp $([char]0x2014) Close Window"
                Within 10 "the sheet at the first X" { (Window-Now $title) -ne [IntPtr]::Zero }
                Start-Sleep -Seconds 1
                The-X (Window-Now)   # under its sheet
                Start-Sleep -Seconds 1
                Need (Shown) "the window went away under its sheet"
                The-X (Window-Now $title)   # as "Close the window"
                Within 10 "the person was told" { Test-Path -LiteralPath "$base\u\window.ini" }
                Write-Host "   the first X says that Basecamp goes on"
            }
            Within 10 "the window goes" { -not (Shown) }
            Start-Sleep -Seconds 5   # Basecamp ends in less
            Need ("$(Host-Now)" -eq "$before" -and $before) "Basecamp ended, or its window's program did: $((Mine | ForEach-Object Name) -join ', ')"
            Need (-not (Shown)) "the window came back by itself"
        }
        Start-It
        Within 5 "the window" { Shown }
        Press-X
        Start-It
        Within 5 "the window is back" { Shown }
        Write-Host "   hidden by the X, and back by a start"
        # As the Explorer says it to the window that Qt has for the icon (qwindowssystemtrayicon.cpp). It says two things for a double click.
        foreach ($said in @{ what = "a click on the icon"; codes = 0x400 }, @{ what = "a double click on it"; codes = 0x400, 0x203, 0x400 }, @{ what = "a click on its message"; codes = 0x405 }) {
            Press-X
            $icon = Window-Now "QTrayIconMessageWindow"
            Need ($icon -ne [IntPtr]::Zero) "no icon"
            foreach ($code in $said.codes) { [void][Lcn.Windows]::PostMessageW($icon, 0x8065, [IntPtr]::Zero, [IntPtr]$code) }
            Within 5 "the window is back after $($said.what)" { Shown }
            Start-Sleep -Seconds 1
            Need (Shown) "the window came and went after $($said.what)"
            Write-Host "   back by $($said.what)"
        }
        Press-X
        $before = Host-Now
        Stop-Process -Id $before[0] -Force
        Within 60 "another program has the window" { $now = Host-Now; $now -and "$now" -ne "$before" -and (Window-Now) -ne [IntPtr]::Zero }
        Start-Sleep -Seconds 5
        Need (-not (Shown)) "a crash brought the window up"
        Start-It
        Within 5 "the window is back after the crash" { Shown }
        Write-Host "   hidden after a crash too, and back by a start"
        Press-X
        $w = Window-Now
        # What Windows says to every window at a log off or a shutdown. It would end the programs then; here they end by themselves or not at all.
        Need ([Lcn.Windows]::Say($w, 0x11, 0, 0x80000000)) "the window does not answer WM_QUERYENDSESSION"
        Need ([Lcn.Windows]::Say($w, 0x16, 1, 0x80000000)) "the window does not answer WM_ENDSESSION"
        Within 60 "Basecamp ends with the computer's session" { (Mine).Count -eq 0 }
        Start-It
        Within 5 "the window at the next start" { Shown }
        $stop = Finish (Begin $logosctl @("--session-dir", "$base\s", "daemon", "stop", "--wait"))
        Need ($stop.code -eq 0) "logosctl daemon stop: $($stop.text)"
        Within 5 "everything ends" { (Mine).Count -eq 0 }
    }
    Row "three starts at once of a session that is not made yet" {
        $base = Join-Path $WorkDir "three"
        New-Folder $base
        $arguments = @("--session-dir", "$base\s", "--user-dir", "$base\u")
        foreach ($run in @(1..3 | ForEach-Object { (Begin $launcher $arguments) })) {
            $end = Finish $run
            Need ($end.code -eq 0) "exit $($end.code): $($end.text)"
        }
        $stop = Finish (Begin $logosctl @("--session-dir", "$base\s", "daemon", "stop", "--wait"))
        Need ($stop.code -eq 0) "logosctl daemon stop: $($stop.text)"
        for ($i = 0; $i -lt 20 -and (Mine).Count; $i++) { Start-Sleep -Milliseconds 250 }
    }

    Row "an error that nothing expected" {
        $base = Join-Path $WorkDir "unexpected"
        $arguments = @("--session-dir", "$base\s", "--user-dir", "$base\u")
        New-Folder $base
        Starts $launcher "$base\s" $arguments
        # The folder of the built-in apps is there and cannot be listed.
        $builtins = Join-Path $BundleDir "share\logos-basecamp\builtins"
        $made = -not (Test-Path -LiteralPath $builtins)
        if ($made) { New-Item -ItemType Directory $builtins | Out-Null }
        $me = "*" + [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
        & icacls $builtins /deny "${me}:(RD)" | Out-Null
        try { $end = Finish (Begin $launcher $arguments) 60 }
        finally {
            & icacls $builtins /remove:d $me | Out-Null
            if ($made) { [IO.Directory]::Delete($builtins) }
        }
        Write-Host "   exit $($end.code): $($end.text)"
        Need ($end.code -eq 1 -and $end.text.Contains("an unexpected error ended the start: ")) "it is not told"
        Need ([IO.File]::ReadAllText("$base\s\logs\launcher.log").Contains("an unexpected error ended the start: ")) "it is not in the log"
        Starts $launcher "$base\s" $arguments
    }

    # The macOS app is such a package. The launcher writes the file with the rights of this person alone.
    Row "a package without its view libraries: the launcher makes them, and the apps run" {
        $base = Join-Path $WorkDir "views"
        $arguments = @("--session-dir", "$base\s", "--user-dir", "$base\u")
        New-Folder $base
        $apps = @(Get-ChildItem -LiteralPath (Join-Path $BundleDir "share\logos-basecamp\builtins") -Recurse -Filter builtin.json | ForEach-Object {
            $app = Get-Content -Raw -LiteralPath $_.FullName | ConvertFrom-Json
            @{ modules = @($app.backend, $app.view); file = (Join-Path $_.DirectoryName $app.stub); made = "$base\s\built-in-views\$($app.stub_digest)\$($app.stub)" }
        })
        Need ($apps.Count -eq 2) "$($apps.Count) built-in apps"
        foreach ($app in $apps) { Move-Item -LiteralPath $app.file -Destination "$($app.file).away" }
        try {
            $end = Finish (Begin $launcher $arguments)
            Need ($end.code -eq 0) "exit $($end.code): $($end.text)"
            foreach ($app in $apps) {
                Need (Test-Path -LiteralPath $app.made) "$($app.made) is not there"
                $who = @((Get-Acl -LiteralPath $app.made).Access | ForEach-Object { "$($_.IdentityReference) $($_.FileSystemRights)" })
                Write-Host "   made, for: $($who -join ', ')"
                foreach ($module in $app.modules) {
                    $one = @("--session-dir", "$base\s", "--timeout", "60s", "module")
                    $started = Finish (Begin $logosctl ($one + @("start", $module, "--instance", $module)))
                    $ready = Finish (Begin $logosctl ($one + @("wait", $module, "--instance", $module, "--state", "ready")))
                    Need ($ready.code -eq 0) "$module is not ready: $($started.text) $($ready.text)"
                }
            }
            $stop = Finish (Begin $logosctl @("--session-dir", "$base\s", "daemon", "stop", "--wait"))
            Need ($stop.code -eq 0) "logosctl daemon stop: $($stop.text)"
            for ($i = 0; $i -lt 20 -and (Mine).Count; $i++) { Start-Sleep -Milliseconds 250 }
            # In place of their folder lies a file: the start ends and says why.
            Remove-Item -Recurse -Force -LiteralPath "$base\s\built-in-views"
            [IO.File]::WriteAllText("$base\s\built-in-views", "")
            $end = Finish (Begin $launcher $arguments)
            Write-Host "   exit $($end.code): $($end.text)"
            Need ($end.code -eq 1 -and $end.text.Contains("The session's folder cannot be written: $base\s") -and $end.text.Contains("$base\s\built-in-views ")) "it is not told"
        } finally {
            foreach ($app in $apps) { Move-Item -LiteralPath "$($app.file).away" -Destination $app.file }
        }
    }

    # [G1480] The places. A new folder directly under C:\ gives every account the right to change what is in it.
    $me = "*" + [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
    $others = "*S-1-5-11"   # every account that is signed in
    function Rights([string[]]$what) {
        & icacls @what 2>&1 | Out-Null
        Need ($LASTEXITCODE -eq 0) "icacls $($what -join ' '): $LASTEXITCODE"
    }
    function Close-Folder([string]$path) { Rights @($path, "/inheritance:r", "/grant:r", "${me}:(OI)(CI)F", "*S-1-5-18:(OI)(CI)F", "*S-1-5-32-544:(OI)(CI)F") }
    function Copy-Package([string]$to) {
        & robocopy $BundleDir $to /E /NFL /NDL /NJH /NJS /NP | Out-Null
        Need ($LASTEXITCODE -lt 8) "robocopy: $LASTEXITCODE"
        $script:packages += $to
    }
    # Basecamp in `package` does not start, says all of `words`, and makes no session and no data.
    function Refused([string]$package, [string[]]$words, [string]$session = "$base\s", [string]$data = "$base\u", [string[]]$arguments = @("--session-dir", $session, "--user-dir", $data)) {
        $end = Finish (Begin (Join-Path $package "bin\LogosBasecamp.exe") $arguments) 30
        Write-Host "   exit $($end.code): $($end.text)"
        Need ($end.code -eq 1) "it did not end with 1"
        foreach ($w in $words) { Need ($end.text.Contains($w)) "not told: $w" }
        Need (-not (Test-Path -LiteralPath $session) -and -not (Test-Path -LiteralPath $data)) "a session or data was made"
    }
    function StartsFrom([string]$package) {
        New-Folder $base
        Starts (Join-Path $package "bin\LogosBasecamp.exe") "$base\s" @("--session-dir", "$base\s", "--user-dir", "$base\u")
        New-Folder $base
    }
    $base = Join-Path $WorkDir "place"
    New-Folder $base
    foreach ($disk in @("$env:SystemDrive\") + @($SecondDisk | Where-Object { $_ })) {
        $made = Join-Path $disk "logos-basecamp-tst-$PID"
        $package = Join-Path $made "Logos Basecamp"
        if (Test-Path -LiteralPath $made) { throw "$made is there already" }
        New-Item -ItemType Directory $made | Out-Null
        try {
            if (-not ((& icacls $made) -match "(Authenticated Users|Users|Everyone).*\((M|F|W)\)")) {
                Left-Out "the places on ${disk}: a new folder there is not open to others"
                continue
            }
            Row "a package in a new folder on $disk" {
                Copy-Package $package
                Refused $package @("Basecamp cannot start from $package. ", "able to change $made,", "Do not move it", "Your apps and data are in another place and stay.")
            }
            Row "the same with the package's own folder closed, and one of its programs open" {
                Close-Folder $package
                Refused $package @("able to change $made,")
                Close-Folder $made
                StartsFrom $package
                $program = Join-Path $package "bin\lcn-qt-host.exe"
                Rights @($program, "/grant", "${others}:(M)")
                Refused $package @("one of its programs, $program.")
                Rights @($program, "/remove:g", $others)
                StartsFrom $package
            }
            Row "a session and data in a new folder on $disk" {
                Rights @($made, "/reset")
                $below = Join-Path $made "below"
                Refused $BundleDir @("Basecamp cannot keep its session in $below\s. ", "able to change $made,", "with --session-dir") "$below\s" "$base\u"
                Refused $BundleDir @("Basecamp cannot keep its data in $below\u. ", "with --user-dir") "$base\s" "$below\u"
                Refused $BundleDir @("Basecamp cannot keep its data in $below\u. ", "with --user-dir") "$below\u\session" "$below\u" @("--user-dir", "$below\u")
                Need (-not (Test-Path -LiteralPath $below)) "$below was made"
            }
            if ($disk -eq "$env:SystemDrive\") {
                Row "out of that folder: a copy starts, what was moved does not" {
                    $copy = Join-Path $WorkDir "copy"
                    & robocopy $package $copy /E /NFL /NDL /NJH /NJS /NP | Out-Null
                    $script:packages += $copy
                    StartsFrom $copy
                    Remove-Item -Recurse -Force -LiteralPath $copy
                    Rights @($package, "/reset", "/T", "/Q")
                    $moved = Join-Path $WorkDir "moved"
                    [IO.Directory]::Move($package, $moved)
                    $script:packages += $moved
                    Refused $moved @("able to change $moved,", "Do not move it")
                    Remove-Item -Recurse -Force -LiteralPath $moved
                }
            }
        } finally {
            Remove-Item -Recurse -Force -LiteralPath $made -ErrorAction SilentlyContinue
        }
    }
    Row "a package and data behind a link" {
        $link = Join-Path $WorkDir "link"
        New-Item -ItemType Junction -Path $link -Target $BundleDir | Out-Null
        $script:packages += $link
        try {
            Refused $link @("Basecamp cannot start through the link $link. ", "from the real folder: $BundleDir.")
            [IO.Directory]::Delete($link)
            New-Item -ItemType Directory (Join-Path $base "real") | Out-Null
            New-Item -ItemType Junction -Path $link -Target (Join-Path $base "real") | Out-Null
            Refused $BundleDir @("Basecamp cannot keep its data in $link\u. $link is a link.", "--user-dir `"$base\real\u`"") "$base\s" "$link\u"
        } finally { [IO.Directory]::Delete($link) }
    }
    if ($DiskWithoutLists) {
        Row "a package on a disk without access lists" {
            $made = Join-Path $DiskWithoutLists "logos-basecamp-tst-$PID"
            try {
                Copy-Package $made
                Refused $made @("Basecamp cannot start from $made. It is on a disk that does not keep whose a file is")
            } finally { Remove-Item -Recurse -Force -LiteralPath $made -ErrorAction SilentlyContinue }
        }
    } else { Left-Out "a disk without access lists: -DiskWithoutLists names none" }
    if (-not $SecondDisk) { Left-Out "a second disk: -SecondDisk names none" }
} finally {
    foreach ($f in $beside + $bare) { Remove-Item -Force -LiteralPath $f -ErrorAction SilentlyContinue }
    foreach ($f in $beside) { (Get-Item -LiteralPath ($f -replace '\.manifest$', '')).LastWriteTime = Get-Date }   # there is none again
    Remove-Item -Recurse -Force -LiteralPath $WorkDir -ErrorAction SilentlyContinue
}

$failed = @($script:rows | Where-Object { -not $_.ok })
Write-Host "$($script:rows.Count - $failed.Count) of $($script:rows.Count) rows passed, $($script:leftOut.Count) not run"
foreach ($r in $script:leftOut) { Write-Host "NOT RUN: $r" }
foreach ($r in $failed) { Write-Host "FAILED: $($r.name)" }
exit $(if ($failed.Count -or -not $script:rows.Count) { 1 } else { 0 })
