# Puts Remix Plus into a game's APK on a PC. The game is checked for anti-cheat first, with the same code as in the app.
# .\tools\Patch-Apk.ps1 game.apk                          writes dist\patched\base.apk; also takes .xapk, .apks and .apkm bundles
# .\tools\Patch-Apk.ps1 base.apk,split_config.arm64.apk   a game that comes in several APKs
# .\tools\Patch-Apk.ps1 game.apk -Install                 installs it on the phone over adb and turns the wrapper on for it
# .\tools\Patch-Apk.ps1 game.apk -Install -Replace        first uninstalls a copy from the store. THIS DELETES THE GAME'S SAVES.
# The wrapper comes from dist (Build-Android.ps1) or from the RemixPlusMobile.apk given with -App. Needs Java 11 or later (JDK).
param([Parameter(Mandatory)][string[]]$Apk, [string]$App, [string]$Output, [switch]$Install, [switch]$Replace, [string]$Key)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (-not $Output) { $Output = "$root/dist/patched" }
if (-not $Key) { $Key = Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) 'RemixPlusMobile/games.p12' }
function Tool($name, $hint) {
  $homes = @($env:JAVA_HOME, "$env:ProgramFiles/Android/Android Studio/jbr") | Where-Object { $_ }
  foreach ($h in $homes) { foreach ($x in "$h/bin/$name.exe", "$h/bin/$name") { if (Test-Path $x) { return $x } } }
  $c = Get-Command $name -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
  if (-not $c) { throw "$name not found. $hint" }
  $c.Source
}
$java = Tool java 'Install a JDK, version 11 or later.'; $javac = Tool javac 'Install a JDK, version 11 or later.'; $keytool = Tool keytool 'Install a JDK, version 11 or later.'

$libraries = "$root/dist"
if ($App) { $libraries = (Resolve-Path $App).Path } elseif (-not (Test-Path "$root/dist/arm64-v8a/libRemixPlusMobile.so") -and (Test-Path "$root/dist/RemixPlusMobile.apk")) { $libraries = "$root/dist/RemixPlusMobile.apk" }
$games = $Apk | ForEach-Object { (Resolve-Path $_).Path }

if (-not (Test-Path $Key)) {
  New-Item -ItemType Directory -Force (Split-Path $Key) | Out-Null
  & $keytool -genkeypair -keystore $Key -storetype PKCS12 -storepass remixplus -alias games -keyalg EC -groupname secp256r1 -dname 'CN=Remix Plus Mobile' -validity 10000
  if ($LASTEXITCODE) { throw 'Could not make a key.' }
}
$classes = Join-Path ([IO.Path]::GetTempPath()) "remixplus-$([Guid]::NewGuid())"
try {
  New-Item -ItemType Directory $classes | Out-Null
  $code = 'AntiCheat', 'ApkFiles', 'ApkSignature', 'AppRenamer', 'GameFiles', 'ManifestEditor', 'Patcher', 'ZipEditor' | ForEach-Object { "$root/app/src/remixplus/mobile/app/$_.java" }
  & $javac -nowarn -encoding UTF-8 -d $classes $code "$root/app/pc/PatchTool.java"
  if ($LASTEXITCODE) { throw 'Could not compile the patcher.' }
  if (Test-Path $Output) { Get-ChildItem $Output -Filter *.apk | Remove-Item }
  $said = & $java -cp $classes PatchTool $libraries $Key remixplus $Output $games
  if ($LASTEXITCODE) { throw 'Nothing was changed.' }
} finally { Remove-Item $classes -Recurse -Force -ErrorAction SilentlyContinue }
$package = ($said | Where-Object { $_ -like 'package *' }) -replace '^package ', ''; $engine = ($said | Where-Object { $_ -like 'engine *' }) -replace '^engine ?', ''
$made = Get-ChildItem $Output -Filter *.apk | Sort-Object { $_.Name -ne 'base.apk' }, Name
Write-Host "$package with Remix Plus:"; $made | ForEach-Object { Write-Host "  $($_.FullName)" }
if (-not $Install) { return }

$adb = (Get-Command adb -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1).Source
if (-not $adb) { $adb = "$env:LOCALAPPDATA/Android/Sdk/platform-tools/adb.exe" }
if (-not (Test-Path $adb)) { throw 'adb not found. Install the Android SDK Platform-Tools.' }
function Phone { $ErrorActionPreference = 'Continue'; $out = & $adb @args 2>&1 | Out-String; [pscustomobject]@{ Ok = -not $LASTEXITCODE; Text = $out.Trim() } }
$files = $made | ForEach-Object { $_.FullName }
$r = Phone install-multiple -r @files
if (-not $r.Ok -and $r.Text -match 'UPDATE_INCOMPATIBLE') {
  if (-not $Replace) { throw "$package is installed from another source. Run this again with -Replace to uninstall it first. THAT DELETES ITS SAVES AND SETTINGS ON THE PHONE." }
  $u = Phone uninstall $package; if (-not $u.Ok) { throw $u.Text }
  $r = Phone install-multiple @files
}
if (-not $r.Ok) { throw $r.Text }
foreach ($s in @('enable_gpu_debug_layers', '1'), @('gpu_debug_app', $package), @('gpu_debug_layers_gles', 'libRemixPlusMobile.so')) { $x = Phone shell settings put global $s[0] $s[1]; if (-not $x.Ok) { throw $x.Text } }
$activity = (Phone shell cmd package resolve-activity --brief $package).Text -split "`n" | Select-Object -Last 1
$start = @('shell', 'am', 'start', '-n', $activity.Trim()); if ($engine -eq 'Unity') { $start += @('-e', 'unity', '-force-gles') }
$x = Phone @start; if (-not $x.Ok) { throw $x.Text }
Write-Host "$package is on the phone and started with Remix Plus."
