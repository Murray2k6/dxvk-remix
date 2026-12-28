# Builds RemixPlusMobile.apk, the app with the Remix Plus library for 64-bit and 32-bit games inside.
# .\tools\Build-App.ps1 [-Key my.p12] [-Password secret] [-Output RemixPlusMobile.apk] [-Install]
# Needs Android Studio's SDK Manager: a platform, the build-tools, the NDK and CMake. Java comes with Android Studio.
# An update must be signed with the same key as the app on the phone. Keep the key file safe and out of the repository.
param([string]$Key, [string]$Password, [string]$Output, [string]$Ndk, [switch]$SkipLibraries, [switch]$Install)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (-not $Output) { $Output = "$root/dist/RemixPlusMobile.apk" }
if (-not $Key) { $Key = Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) 'RemixPlusMobile/app.p12' }
if (-not $Password) { $Password = $env:REMIX_MOBILE_KEY_PASSWORD }
if (-not $Password) { if (Test-Path $Key) { $Password = Read-Host "Password of $Key" } else { $Password = Read-Host 'Choose a password for the new signing key (6 characters or more)' } }

$sdk = @($env:ANDROID_HOME, $env:ANDROID_SDK_ROOT, "$env:LOCALAPPDATA/Android/Sdk") | Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
if (-not $sdk) { throw 'Android SDK not found. Install Android Studio, or set ANDROID_HOME.' }
$number = { [version](($_.Name -replace '^android-', '' -replace '[^\d.].*$', '') + '.0' -replace '^(\d+(\.\d+){1,3}).*$', '$1') }
$tools = Get-ChildItem "$sdk/build-tools" -Directory | Sort-Object $number | Select-Object -Last 1 -ExpandProperty FullName
$platform = Get-ChildItem "$sdk/platforms" -Directory | Where-Object { $_.Name -match '^android-\d' } | Sort-Object $number | Select-Object -Last 1 -ExpandProperty FullName
if (-not $tools -or -not $platform) { throw 'Install an Android platform and the build-tools from the SDK Manager.' }
$jdk = @($env:JAVA_HOME, "$env:ProgramFiles/Android/Android Studio/jbr") | Where-Object { $_ -and (Test-Path "$_/bin") } | Select-Object -First 1
if (-not $jdk) { throw 'Java not found. Install Android Studio, or set JAVA_HOME to a JDK.' }
$env:JAVA_HOME = $jdk; $env:PATH = "$jdk/bin$([IO.Path]::PathSeparator)$env:PATH"
function Run { $exe, $rest = $args; & $exe @rest; if ($LASTEXITCODE) { throw "$(Split-Path $exe -Leaf) failed" } }
$bat = if ($env:OS -eq 'Windows_NT') { '.bat' } else { '' }

if (-not $SkipLibraries) { $a = @{ Abi = 'arm64-v8a', 'armeabi-v7a' }; if ($Ndk) { $a.Ndk = $Ndk }; & "$PSScriptRoot/Build-Android.ps1" @a }
$t = Join-Path ([IO.Path]::GetTempPath()) "remixplus-$([Guid]::NewGuid())"
try {
  New-Item -ItemType Directory "$t/classes", "$t/apk/lib" | Out-Null
  $sources = Get-ChildItem "$root/app/src" -Recurse -Filter *.java | ForEach-Object { $_.FullName }
  Run javac -nowarn -encoding UTF-8 -source 8 -target 8 -bootclasspath "$platform/android.jar" -d "$t/classes" $sources
  Run jar cf "$t/classes.jar" -C "$t/classes" .
  Run "$tools/d8$bat" --release --min-api 29 --lib "$platform/android.jar" --output "$t/apk" "$t/classes.jar"
  foreach ($abi in 'arm64-v8a', 'armeabi-v7a') {
    New-Item -ItemType Directory "$t/apk/lib/$abi" | Out-Null
    Copy-Item "$root/dist/$abi/libRemixPlusMobile.so" "$t/apk/lib/$abi/"
  }
  Copy-Item "$root/app/assets" "$t/assets" -Recurse
  # The part that goes into every game. It has to run in a game for an older Android, too.
  New-Item -ItemType Directory "$t/starter", "$t/starter-dex" | Out-Null
  Run javac -nowarn -encoding UTF-8 -source 8 -target 8 -bootclasspath "$platform/android.jar" -d "$t/starter" "$root/app/starter/remixplus/start/Starter.java"
  Run jar cf "$t/starter.jar" -C "$t/starter" .
  Run "$tools/d8$bat" --release --min-api 21 --lib "$platform/android.jar" --output "$t/starter-dex" "$t/starter.jar"
  Copy-Item "$t/starter-dex/classes.dex" "$t/assets/starter.dex"
  Get-Content "$root/../ThirdPartyLicenses.txt", "$root/../LICENSE-MIT" -Encoding UTF8 | Set-Content "$t/assets/licenses.txt" -Encoding UTF8
  Run "$tools/aapt" package -f -M "$root/app/AndroidManifest.xml" -S "$root/app/res" -A "$t/assets" -I "$platform/android.jar" -F "$t/raw.apk" "$t/apk"
  Run "$tools/zipalign" -f 4 "$t/raw.apk" "$t/aligned.apk"
  if (-not (Test-Path $Key)) {
    New-Item -ItemType Directory -Force (Split-Path $Key) | Out-Null
    Run keytool -genkeypair -keystore $Key -storetype PKCS12 -storepass $Password -alias remix -keyalg RSA -keysize 3072 -dname 'CN=Remix Plus Mobile' -validity 10000
    Write-Host "Made a new signing key: $Key. Every later version needs it, so keep a copy."
  }
  New-Item -ItemType Directory -Force (Split-Path $Output) | Out-Null
  $env:REMIX_MOBILE_SIGN = $Password
  Run "$tools/apksigner$bat" sign --ks $Key --ks-pass env:REMIX_MOBILE_SIGN --v1-signing-enabled false --out $Output "$t/aligned.apk"
  Run "$tools/apksigner$bat" verify --min-sdk-version 29 $Output
  Remove-Item "$Output.idsig" -ErrorAction SilentlyContinue
} finally { $env:REMIX_MOBILE_SIGN = $null; Remove-Item $t -Recurse -Force -ErrorAction SilentlyContinue }
Write-Host $Output
if ($Install) { Run "$sdk/platform-tools/adb" install -r $Output }
