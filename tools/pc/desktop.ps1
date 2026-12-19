# Runs a job as a tracked background task, so it survives past the command
# that started it, or past this session restarting. Jobs start through a
# scheduled task to get that independence.
# Each job gets a folder in runs/ holding its settings, status and logs.
# Call with "&" and single-quoted arguments from a PowerShell session.
# Keep this file ASCII: Windows PowerShell 5.1 misreads UTF-8 without a BOM.

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('start', 'status', 'logs', 'stop', 'screenshot', 'list', 'uninstall', '_run', '_capture')]
    [string]$Action,
    [string]$Job,
    [string]$Exe,
    [string]$ArgLine = '',
    [string]$Cwd,
    [int]$Tail = 50,
    [string]$Shot
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$Repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$Runs = Join-Path $Repo 'runs'
$TaskName = 'TouhouAI14_desktop'

function Get-JobDir {
    if (-not $Job) { throw 'A job name is required.' }
    if ($Job -notmatch '^[A-Za-z0-9_.-]+$') { throw "Bad job name: $Job" }
    return (Join-Path $Runs $Job)
}

function Write-JsonFile([string]$Path, $Value) {
    # Write then rename, so a reader never sees a half-written file.
    $tmp = "$Path.$PID.tmp"
    $Value | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $tmp -Encoding ascii
    Move-Item -LiteralPath $tmp -Destination $Path -Force
}

function Read-Status([string]$Dir) {
    $path = Join-Path $Dir 'status.json'
    if (-not (Test-Path -LiteralPath $path)) { return $null }
    return (Get-Content -LiteralPath $path -Raw | ConvertFrom-Json)
}

function Update-Status([string]$Dir, [hashtable]$Fields) {
    $merged = @{}
    $current = Read-Status $Dir
    if ($current) { $current.PSObject.Properties | ForEach-Object { $merged[$_.Name] = $_.Value } }
    foreach ($k in $Fields.Keys) { $merged[$k] = $Fields[$k] }
    Write-JsonFile (Join-Path $Dir 'status.json') $merged
}

function Test-Alive($ProcessId, $StartTime) {
    # Compares start times so a reused process ID doesn't count as the job.
    if (-not $ProcessId) { return $false }
    $p = Get-Process -Id $ProcessId -ErrorAction SilentlyContinue
    if (-not $p) { return $false }
    if (-not $StartTime) { return $true }
    try { return ($p.StartTime.ToString('o') -eq $StartTime) } catch { return $false }
}

function Get-LiveStatus([string]$Dir) {
    $s = Read-Status $Dir
    if (-not $s) { return $null }
    if ($s.state -in @('starting', 'running')) {
        $jobAlive = Test-Alive $s.pid $s.processStart
        $runnerAlive = Test-Alive $s.runnerPid $s.runnerStart
        # The runner writes the final state, so without it nothing else will.
        if (-not $jobAlive -and -not $runnerAlive) {
            # The runner may have written the final state just before exiting, so read it again.
            $s = Read-Status $Dir
            if ($s.state -in @('starting', 'running')) {
                $stopped = Test-Path -LiteralPath (Join-Path $Dir 'stop.requested')
                Update-Status $Dir @{ state = $(if ($stopped) { 'stopped' } else { 'lost' }); endTime = (Get-Date).ToString('o') }
                $s = Read-Status $Dir
            }
        }
    }
    return $s
}

function Start-OnDesktop([string]$Arguments) {
    $script = Join-Path $PSScriptRoot 'desktop.ps1'
    $taskArgs = "-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File `"$script`" $Arguments"
    $action = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument $taskArgs
    $principal = New-ScheduledTaskPrincipal -UserId $env:USERNAME -LogonType Interactive -RunLevel Limited
    # Parallel keeps a running job alive when the next one starts. No time limit, for long runs.
    $settings = New-ScheduledTaskSettingsSet -MultipleInstances Parallel -ExecutionTimeLimit ([TimeSpan]::Zero) `
        -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries
    Register-ScheduledTask -TaskName $TaskName -Action $action -Principal $principal -Settings $settings -Force | Out-Null
    Start-ScheduledTask -TaskName $TaskName
}

function Invoke-Start {
    $dir = Get-JobDir
    if (-not $Exe) { throw 'An executable is required.' }
    if (Test-Path -LiteralPath $dir) { throw "Job already exists: $Job" }
    New-Item -ItemType Directory -Force -Path $dir | Out-Null

    $workDir = $Cwd
    if (-not $workDir) {
        $workDir = if ([IO.Path]::IsPathRooted($Exe)) { Split-Path -Parent $Exe } else { $Repo }
    }
    $commit = (& git -C $Repo rev-parse HEAD 2>$null)
    Write-JsonFile (Join-Path $dir 'job.json') @{
        exe = $Exe; argLine = $ArgLine; cwd = $workDir; commit = $commit; created = (Get-Date).ToString('o')
    }
    Update-Status $dir @{ state = 'queued' }
    # Every start re-registers the one task and then runs it, so two starts at the same moment
    # raced: both ran the second job's definition, one job stayed queued and the other started
    # twice (seen 2026-12-19). Starts take turns, each holding the lock until its own job has left
    # 'queued', which means the task has read its arguments.
    $lock = New-Object System.Threading.Mutex($false, 'Global\TouhouAI14_desktop_start')
    try {
        try { [void]$lock.WaitOne(60000) } catch [System.Threading.AbandonedMutexException] { }
        Start-OnDesktop "-Action _run -Job $Job"

        # Report once the job has actually started, then return and leave it running.
        for ($i = 0; $i -lt 30; $i++) {
            $s = Read-Status $dir
            if ($s.state -notin @('queued', 'starting')) { break }
            Start-Sleep -Milliseconds 500
        }
    } finally {
        try { $lock.ReleaseMutex() } catch { }
        $lock.Dispose()
    }
    $s = Get-LiveStatus $dir
    $s | ConvertTo-Json -Depth 5
    if ($s.state -eq 'failed') { exit 1 }
    if ($s.state -eq 'queued') { throw 'Job did not start within 15 seconds. Is someone logged in on the PC?' }
}

function Invoke-Run {
    $dir = Get-JobDir
    $spec = Get-Content -LiteralPath (Join-Path $dir 'job.json') -Raw | ConvertFrom-Json
    $me = Get-Process -Id $PID
    Update-Status $dir @{
        state = 'starting'; runnerPid = $PID; runnerStart = $me.StartTime.ToString('o'); session = $me.SessionId
    }
    try {
        $startArgs = @{
            FilePath               = $spec.exe
            WorkingDirectory       = $spec.cwd
            RedirectStandardOutput = (Join-Path $dir 'stdout.log')
            RedirectStandardError  = (Join-Path $dir 'stderr.log')
            NoNewWindow            = $true
            PassThru               = $true
        }
        if ($spec.argLine) { $startArgs.ArgumentList = $spec.argLine }
        $p = Start-Process @startArgs
        # Touching Handle keeps it open, otherwise ExitCode can come back empty.
        $null = $p.Handle
        Update-Status $dir @{
            state = 'running'; pid = $p.Id; processStart = $p.StartTime.ToString('o'); startTime = (Get-Date).ToString('o')
        }
        $p.WaitForExit()
        $final = if (Test-Path -LiteralPath (Join-Path $dir 'stop.requested')) { 'stopped' } else { 'exited' }
        Update-Status $dir @{ state = $final; exitCode = $p.ExitCode; endTime = (Get-Date).ToString('o') }
    }
    catch {
        Update-Status $dir @{ state = 'failed'; error = $_.Exception.Message; endTime = (Get-Date).ToString('o') }
    }
}

function Invoke-Status {
    $dir = Get-JobDir
    $s = Get-LiveStatus $dir
    if (-not $s) { throw "No such job: $Job" }
    $s | ConvertTo-Json -Depth 5
}

function Invoke-Logs {
    $dir = Get-JobDir
    if (-not (Test-Path -LiteralPath $dir)) { throw "No such job: $Job" }
    foreach ($name in 'stdout.log', 'stderr.log') {
        $path = Join-Path $dir $name
        "--- $name"
        if (Test-Path -LiteralPath $path) { Get-Content -LiteralPath $path -Tail $Tail }
    }
}

function Invoke-Stop {
    $dir = Get-JobDir
    $s = Get-LiveStatus $dir
    if (-not $s) { throw "No such job: $Job" }
    if ($s.state -notin @('starting', 'running')) { $s | ConvertTo-Json -Depth 5; return }
    New-Item -ItemType File -Force -Path (Join-Path $dir 'stop.requested') | Out-Null
    if (Test-Alive $s.pid $s.processStart) {
        # /T also closes anything the program started. taskkill's exit code is checked below instead.
        $ErrorActionPreference = 'Continue'
        & taskkill.exe /PID $s.pid /T /F 2>&1 | Out-Null
        $ErrorActionPreference = 'Stop'
    }
    for ($i = 0; $i -lt 20; $i++) {
        $s = Get-LiveStatus $dir
        if ($s.state -notin @('starting', 'running')) { break }
        Start-Sleep -Milliseconds 250
    }
    $s | ConvertTo-Json -Depth 5
    if ($s.state -in @('starting', 'running')) { throw "Job is still running: $Job" }
}

function Invoke-List {
    if (-not (Test-Path -LiteralPath $Runs)) { return }
    Get-ChildItem -LiteralPath $Runs -Directory | Sort-Object Name | ForEach-Object {
        $s = Get-LiveStatus $_.FullName
        if ($s) { '{0,-12} {1}' -f $s.state, $_.Name }
    }
}

function Invoke-Screenshot {
    $dir = Get-JobDir
    $s = Get-LiveStatus $dir
    if (-not $s) { throw "No such job: $Job" }
    if ($s.state -ne 'running') { throw "Job is not running: $($s.state)" }
    $name = Get-Date -Format 'yyyyMMdd-HHmmss'
    $shots = Join-Path $dir 'shots'
    New-Item -ItemType Directory -Force -Path $shots | Out-Null
    Start-OnDesktop "-Action _capture -Job $Job -Shot $name"
    $result = Join-Path $shots "$name.json"
    for ($i = 0; $i -lt 40 -and -not (Test-Path -LiteralPath $result); $i++) { Start-Sleep -Milliseconds 500 }
    if (-not (Test-Path -LiteralPath $result)) { throw 'Screenshot timed out after 20 seconds.' }
    $r = Get-Content -LiteralPath $result -Raw | ConvertFrom-Json
    $r | ConvertTo-Json
    if (-not $r.ok) { exit 1 }
    "shot=$Job/shots/$name.png"
}

function Invoke-Capture {
    # Captures only the job's own window, never the whole screen.
    $dir = Get-JobDir
    $shots = Join-Path $dir 'shots'
    $result = Join-Path $shots "$Shot.json"
    $bmp = $null
    $gfx = $null
    try {
        Add-Type -AssemblyName System.Drawing
        Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class TouhouWin32 {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
}
'@
        [void][TouhouWin32]::SetProcessDPIAware()
        $s = Read-Status $dir
        $hwnd = (Get-Process -Id $s.pid).MainWindowHandle
        if ($hwnd -eq [IntPtr]::Zero) {
            # The job may be a launcher, with the window on the program it started.
            $children = Get-CimInstance Win32_Process -Filter "ParentProcessId = $($s.pid)"
            foreach ($child in $children) {
                $p = Get-Process -Id $child.ProcessId -ErrorAction SilentlyContinue
                if ($p -and $p.MainWindowHandle -ne [IntPtr]::Zero) { $hwnd = $p.MainWindowHandle; break }
            }
        }
        if ($hwnd -eq [IntPtr]::Zero) { throw 'The job has no window.' }
        if ([TouhouWin32]::IsIconic($hwnd)) { throw 'The window is minimized.' }
        $rect = New-Object TouhouWin32+RECT
        [void][TouhouWin32]::GetWindowRect($hwnd, [ref]$rect)
        $w = $rect.Right - $rect.Left
        $h = $rect.Bottom - $rect.Top
        if ($w -le 0 -or $h -le 0) { throw "Bad window size: ${w}x${h}" }

        $bmp = New-Object System.Drawing.Bitmap $w, $h
        $gfx = [System.Drawing.Graphics]::FromImage($bmp)
        $hdc = $gfx.GetHdc()
        # 2 = PW_RENDERFULLCONTENT, which can capture some D3D windows.
        $printed = [TouhouWin32]::PrintWindow($hwnd, $hdc, 2)
        $gfx.ReleaseHdc($hdc)

        $first = $bmp.GetPixel(0, 0).ToArgb()
        $blank = $true
        for ($y = 0; $y -lt $h -and $blank; $y += [Math]::Max(1, [int]($h / 24))) {
            for ($x = 0; $x -lt $w; $x += [Math]::Max(1, [int]($w / 24))) {
                if ($bmp.GetPixel($x, $y).ToArgb() -ne $first) { $blank = $false; break }
            }
        }
        $method = 'PrintWindow'
        if (-not $printed -or $blank) {
            # Copying from the screen would pick up anything covering the game, so require it in front.
            if ([TouhouWin32]::GetForegroundWindow() -ne $hwnd) {
                throw 'PrintWindow gave a blank image and the window is not in front, so nothing was captured.'
            }
            $gfx.CopyFromScreen($rect.Left, $rect.Top, 0, 0, $bmp.Size)
            $method = 'CopyFromScreen'
        }
        $png = Join-Path $shots "$Shot.png"
        $bmp.Save($png, [System.Drawing.Imaging.ImageFormat]::Png)
        Write-JsonFile $result @{ ok = $true; method = $method; width = $w; height = $h }
    }
    catch {
        Write-JsonFile $result @{ ok = $false; error = $_.Exception.Message }
    }
    finally {
        if ($gfx) { $gfx.Dispose() }
        if ($bmp) { $bmp.Dispose() }
    }
}

switch ($Action) {
    'start' { Invoke-Start }
    '_run' { Invoke-Run }
    'status' { Invoke-Status }
    'logs' { Invoke-Logs }
    'stop' { Invoke-Stop }
    'list' { Invoke-List }
    'screenshot' { Invoke-Screenshot }
    '_capture' { Invoke-Capture }
    'uninstall' {
        Unregister-ScheduledTask -TaskName $TaskName -Confirm:$false -ErrorAction SilentlyContinue
        "Removed task $TaskName"
    }
}

# Otherwise the exit code of the last tool run here, like taskkill, would be reported instead.
exit 0
