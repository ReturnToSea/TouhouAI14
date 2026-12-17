# Speed of 12 copies with the AI's input switches: no AI, everything on, deciding every frame,
# no look-ahead, no count of every bullet. Run it as a desktop.ps1 job; results in
# runs\speed-switches.txt and each runs\spd-*-n\speed.jsonl.
Set-Location (Join-Path $env:USERPROFILE 'Documents\GitHub\TouhouAI14')
$out = 'runs\speed-switches.txt'
"started $(Get-Date -Format s)" | Set-Content $out
$runs = @(
    @{Name = 'spd2-noai'},
    @{Name = 'spd2-all'; AiHidden = 128},
    @{Name = 'spd2-every1'; AiHidden = 128; AiEvery = 1},
    @{Name = 'spd2-nolook'; AiHidden = 128; AiFlags = 1},
    @{Name = 'spd2-nosum'; AiHidden = 128; AiFlags = 2}
)
foreach ($r in $runs) {
    & tools\pc\speedtest.ps1 @r -Copies 12 -Seconds 20 -LaunchOptions 'mute nosound' | Out-Null
    "== $($r.Name), th14 still running: $(@(Get-Process th14 -ErrorAction SilentlyContinue).Count)" | Add-Content $out
    python tools\pc\speed_report.py $r.Name 12 | Add-Content $out
}
"done $(Get-Date -Format s)" | Add-Content $out
