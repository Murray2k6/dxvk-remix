# Records one game with Tracy, over adb. First switch on "Tracy profiler" on the Stats page of the Remix menu in that game.
# .\tools\Profile-Game.ps1 com.example.game                 records for 20 seconds, to dist\profiles\com.example.game\<version> <time>.tracy
# .\tools\Profile-Game.ps1 com.example.game -Seconds 60
# .\tools\Profile-Game.ps1                                  the same, when only one game is waiting for Tracy
# -Tracy names the folder with capture.exe, from https://github.com/wolfpld/tracy/releases/tag/v0.8. Newer versions do not fit.
# Each game gets a folder of its own, and the script only connects to a port that belongs to that game.
param([string]$Package, [int]$Seconds = 20, [string]$Tracy, [string]$Output)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$adb = (Get-Command adb -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1).Source
if (-not $adb) { $adb = "$env:LOCALAPPDATA/Android/Sdk/platform-tools/adb.exe" }
if (-not (Test-Path $adb)) { throw 'adb not found. Install the Android SDK Platform-Tools.' }
$capture = foreach ($n in 'capture.exe', 'tracy-capture', 'capture') { if ($Tracy) { Get-Item (Join-Path $Tracy $n) -ErrorAction SilentlyContinue | ForEach-Object FullName } elseif ($n -ne 'capture') { (Get-Command $n -CommandType Application -ErrorAction SilentlyContinue).Source } }
$capture = @($capture | Where-Object { $_ })[0]
if (-not $capture) { throw 'capture.exe not found. Unpack Tracy 0.8 from https://github.com/wolfpld/tracy/releases/tag/v0.8 and pass its folder with -Tracy.' }
function Phone { $ErrorActionPreference = 'Continue'; $out = & $adb @args 2>&1 | Out-String; if ($LASTEXITCODE) { throw "adb $args`n$out" }; $out.Trim() }

# Which app listens on which of Tracy's ports. Android gives every app a user ID.
$apps = @{}; foreach ($m in [regex]::Matches((Phone shell pm list packages -U), 'package:(\S+) uid:(\d+)')) { $apps[$m.Groups[2].Value] = $m.Groups[1].Value }
$waiting = @{}
foreach ($m in [regex]::Matches((Phone shell cat /proc/net/tcp), '(?m)^\s*\d+: 0100007F:([0-9A-F]{4}) \S+ 0A \S+ \S+ \S+\s+(\d+)')) {
  $port = [Convert]::ToInt32($m.Groups[1].Value, 16)
  if ($port -ge 8086 -and $port -lt 8106 -and $apps[$m.Groups[2].Value]) { $waiting[$apps[$m.Groups[2].Value]] = $port }
}
if (-not $Package) {
  if ($waiting.Count -ne 1) { throw $(if ($waiting.Count) { "Name one of the games that are waiting: $(($waiting.Keys | Sort-Object) -join ', ')" } else { 'No game is waiting for Tracy. Switch on "Tracy profiler" on the Stats page of the Remix menu.' }) }
  $Package = @($waiting.Keys)[0]
}
if (-not $waiting[$Package]) { throw "$Package is not waiting for Tracy. Start it from the app, and switch on `"Tracy profiler`" on the Stats page of the Remix menu." }

$version = [regex]::Match((Phone shell dumpsys package $Package), 'versionName=(\S+)').Groups[1].Value -replace '[^\w.-]', '_'
if (-not $Output) { $Output = "$root/dist/profiles/$Package/$version $(Get-Date -Format 'yyyy-MM-dd HH-mm-ss').tracy" }
New-Item -ItemType Directory -Force (Split-Path $Output -Parent) | Out-Null
$local = Phone forward tcp:0 "tcp:$($waiting[$Package])"
try {
  Write-Host "Recording $Package for $Seconds seconds. Play the part that you want to look at."
  & $capture -a 127.0.0.1 -p $local -s $Seconds -f -o $Output | Out-Null
} finally { Phone forward --remove "tcp:$local" | Out-Null }
if (-not (Test-Path $Output)) { throw 'Nothing was recorded.' }
Write-Host "Open this in Tracy 0.8: $Output"
