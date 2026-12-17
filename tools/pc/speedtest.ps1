# Speed test with several muted copies of the hooked game, which speed up together.
#
#   & tools\pc\speedtest.ps1 -Name NAME -Copies 12 [-Seconds 15] [-Speed no-draw] [-Skip sound]
#                            [-AiHidden 128] [-AiFlags N] [-AiEvery N] [-LaunchOptions "mute nosound"]
#
# Each copy goes through the menus straight after launching, because the title screen starts a
# demo if left alone. They then wait in Stage 1, and all speed up at the same moment. Every copy
# and its control script are desktop jobs, so the test survives this session ending.
# Results: runs\NAME-<n>\speed.jsonl. Summarize with tools\pc\speed_report.py NAME.
param(
    [Parameter(Mandatory = $true)][string]$Name,
    [int]$Copies = 12,
    [int]$Seconds = 15,
    [string]$Speed = 'no-draw',
    [string]$Keys = 'z',
    [string]$Skip = 'sound',
    [int]$AiHidden = 0,
    [int]$AiGrid = 0,
    [int]$AiFlags = 0,
    [int]$AiEvery = 0,
    [string]$LaunchOptions = 'mute'
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$game = Join-Path $env:USERPROFILE 'Desktop\Touhou Ai\Touhou 14 - Double-Dealing Character'
$desktop = Join-Path $PSScriptRoot 'desktop.ps1'
$python = (Get-Command python).Source
Set-Location $repo

# Time for launching each copy, plus the menus, before they all speed up.
$startAt = [int][double]::Parse((python -c "import time; print(time.time())")) + $Copies * 7 + 35
$extra = @()
if ($Skip) { $extra += "--skip $Skip" }
if ($AiHidden) { $extra += "--ai-hidden $AiHidden --ai-grid $AiGrid --ai-flags $AiFlags --ai-every $AiEvery" }

$gamePids = @{}
for ($n = 1; $n -le $Copies; $n++) {
    $job = "$Name-$n"
    & $desktop -Action start -Job $job -Exe "$repo\native\build\launch.exe" -Cwd $repo `
        -ArgLine "`"$game\th14.exe`" `"$repo\native\build\th14hook.dll`" `"$repo\runs\$job\hook.log`" $LaunchOptions" | Out-Null
    $gamePid = $null
    for ($i = 0; $i -lt 50 -and -not $gamePid; $i++) {
        Start-Sleep -Milliseconds 200
        $line = Select-String -Path "runs\$job\stdout.log" -Pattern 'pid (\d+)' -ErrorAction SilentlyContinue
        if ($line) { $gamePid = $line.Matches[0].Groups[1].Value }
    }
    if (-not $gamePid) { throw "No game pid for $job" }
    $gamePids[$n] = [int]$gamePid
    $ctlArgs = "tools\pc\th14_control.py --pid $gamePid speedtest --speed $Speed --seconds $Seconds --keys $Keys " +
        "--start-at $startAt $($extra -join ' ') --out $repo\runs\$job\speed.jsonl"
    & $desktop -Action start -Job "ctl-$job" -Exe $python -Cwd $repo -ArgLine $ctlArgs | Out-Null
}

# Wait for every control script to finish.
$deadline = (Get-Date).AddSeconds($Copies * 7 + 35 + $Seconds + 120)
do {
    Start-Sleep 2
    $running = 0
    for ($n = 1; $n -le $Copies; $n++) {
        $status = Get-Content "runs\ctl-$Name-$n\status.json" -Raw | ConvertFrom-Json
        if ($status.state -in @('queued', 'starting', 'running')) { $running++ }
    }
} while ($running -and (Get-Date) -lt $deadline)

for ($n = 1; $n -le $Copies; $n++) {
    $status = Get-Content "runs\ctl-$Name-$n\status.json" -Raw | ConvertFrom-Json
    '{0}: control {1}, exit {2}' -f "$Name-$n", $status.state, $status.exitCode
    & $desktop -Action stop -Job "ctl-$Name-$n" 2>$null | Out-Null
    & $desktop -Action stop -Job "$Name-$n" 2>$null | Out-Null
    # The job is the launcher, which can exit before the game does: stop the game by its own pid.
    $p = Get-Process -Id $gamePids[$n] -ErrorAction SilentlyContinue
    if ($p -and $p.ProcessName -eq 'th14') { Stop-Process -Id $p.Id -Confirm:$false -ErrorAction SilentlyContinue }
}
