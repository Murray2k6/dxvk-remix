#!/bin/bash
# Tests the detection and the patcher on a PC, then checks the patched games with aapt, zipalign and apksigner.
# usage: test/run_tests.sh LIBRARY.so    Set ANDROID_JAR, and have the SDK's build-tools on PATH.
set -e
library=$(readlink -f "$1")
cd "$(dirname "$0")/.."
# Android refuses such a library in an app that already runs, which is how every game gets it.
if readelf -d "$library" | grep -q STATIC_TLS; then echo "FAILED  the library uses initial-exec thread storage"; exit 1; fi
jar=${ANDROID_JAR:-/usr/lib/android-sdk/platforms/android-23/android.jar}
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT

manifest() { # folder, package attributes, inside of <application>
  mkdir -p "$t/$1"
  cat > "$t/$1/AndroidManifest.xml" <<XML
<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="com.sample.game" android:versionCode="7" $2>
<uses-sdk android:minSdkVersion="21" android:targetSdkVersion="33"/><application android:label="Sample" android:hasCode="false" android:extractNativeLibs="false">$3</application></manifest>
XML
}
mkdir -p "$t/res/values"
echo '<resources><string name="hello">hello</string></resources>' > "$t/res/values/strings.xml"
sample() { # name, content folder
  aapt package -f -M "$t/m-$1/AndroidManifest.xml" -S "$t/res" -I "$jar" -F "$t/$1-raw.apk" -0 so "$2" > /dev/null
  zipalign -f 4 "$t/$1-raw.apk" "$t/$1-aligned.apk"
  apksigner sign --ks "$t/o.p12" --ks-pass pass:123456 --out "$t/$1.apk" "$t/$1-aligned.apk"
}
keytool -genkeypair -keystore "$t/o.p12" -storepass 123456 -alias a -keyalg RSA -keysize 2048 -dname CN=original -validity 1000 2> /dev/null
keytool -genkeypair -keystore "$t/k.p12" -storepass 123456 -alias k -keyalg EC -groupname secp256r1 -dname CN=remix -validity 1000 2> /dev/null
mkdir -p "$t/full/lib/arm64-v8a" "$t/full/lib/armeabi-v7a" "$t/full/assets/bin/Data" "$t/libs/lib/arm64-v8a" "$t/none/assets"
head -c 300000 /dev/urandom > "$t/full/lib/arm64-v8a/libunity.so"
head -c 90001 /dev/urandom > "$t/full/lib/arm64-v8a/libil2cpp.so"
cp "$t/full/lib/arm64-v8a/libunity.so" "$t/full/lib/armeabi-v7a/"
cp "$t/full/lib/arm64-v8a/"*.so "$t/libs/lib/arm64-v8a/"
echo hello > "$t/full/assets/bin/Data/level0"
echo hello > "$t/none/assets/x"
manifest m-plain 'android:versionName="1.2 ünï"' '<activity android:name=".Main"><intent-filter><action android:name="android.intent.action.MAIN"/><category android:name="android.intent.category.LAUNCHER"/></intent-filter></activity>'
manifest m-base '' '<meta-data android:name="com.android.graphics.injectLayers.enable" android:value="false"/><meta-data android:name="x" android:value="12"/>'
manifest m-copy 'android:sharedUserId="com.sample.shared"' '<activity android:name=".Main" android:label="@string/hello" android:taskAffinity="com.sample.game"/><activity-alias android:name="Alias" android:targetActivity=".Main"/><service android:name="org.lib.Push" android:process="com.sample.game:push" android:permission="com.sample.game.permission.C2D"/><provider android:name="org.lib.Files" android:authorities="com.sample.game.files;org.lib.files"/><meta-data android:name="com.sample.game.KEY" android:value="com.sample.game"/>'
sed -i 's|<uses-sdk|<permission android:name="com.sample.game.permission.C2D"/><permission android:name="org.lib.PERMISSION"/><uses-permission android:name="com.sample.game.permission.C2D"/><uses-permission android:name="android.permission.INTERNET"/><uses-sdk|' "$t/m-copy/AndroidManifest.xml"
manifest m-split 'split="config.arm64_v8a"' ''
manifest m-pairip '' '<activity android:name="com.pairip.licensecheck.LicenseActivity"/>'
manifest m-code '' '<activity android:name=".Main"/>'
sed -i 's| android:hasCode="false"||' "$t/m-code/AndroidManifest.xml"
cp -r "$t/libs" "$t/code"; echo first > "$t/code/classes.dex"; echo second > "$t/code/classes2.dex"
./build_starter.sh "$jar" "$t/starter.dex"
sample code "$t/code"
sample pairip "$t/none"; sample plain "$t/full"; sample base "$t/none"; sample copy "$t/none"; sample split "$t/libs"

mkdir "$t/classes"
javac -nowarn -d "$t/classes" $(ls src/remixplus/mobile/app/{AntiCheat,GameFiles,AppRenamer,ManifestEditor,ZipEditor,ApkSignature,Patcher}.java) test/PatcherTest.java
java -cp "$t/classes" PatcherTest "$t" "$library"

for f in out1/base out2/base out2/split_1 out4/base out4/split_1; do
  apksigner verify --min-sdk-version 29 "$t/$f.apk"
  zipalign -c -p 4 "$t/$f.apk"
  echo "ok      $f.apk: signature and alignment"
done
added=$(diff <(aapt dump xmltree "$t/plain.apk" AndroidManifest.xml) <(aapt dump xmltree "$t/out1/base.apk" AndroidManifest.xml) || true)
[ "$(echo "$added" | grep -c '^>')" = 3 ] && ! echo "$added" | grep -q '^<' && echo "$added" | grep -q 'injectLayers.enable' && echo "$added" | grep -q '0xffffffff' && echo "ok      the manifest gained the flag and nothing else" || { echo "FAILED  manifest"; echo "$added"; exit 1; }
[ "$(aapt dump xmltree "$t/out2/base.apk" AndroidManifest.xml | grep -A1 'injectLayers' | grep -c 0xffffffff)" = 1 ] && [ "$(aapt dump xmltree "$t/out2/base.apk" AndroidManifest.xml | grep -c 'meta-data')" = 2 ] && echo "ok      an old flag that says no is replaced" || { echo "FAILED  old flag"; exit 1; }
aapt dump badging "$t/out1/base.apk" | grep -q "versionName='1.2 ünï'" && echo "ok      the version name is intact"
python3 - "$t/out1/base.apk" "$t/out2/split_1.apk" <<'PY'
import struct, sys, zipfile
for p in sys.argv[1:]:
    z = zipfile.ZipFile(p); assert z.testzip() is None; f = open(p, 'rb')
    for i in z.infolist():
        if i.filename.endswith('.so'):
            f.seek(i.header_offset + 26); n, e = struct.unpack('<HH', f.read(4))
            assert i.compress_type == 0 and (i.header_offset + 30 + n + e) % 16384 == 0, i.filename
    r = z.getinfo('resources.arsc'); f.seek(r.header_offset + 26); n, e = struct.unpack('<HH', f.read(4))
    assert r.compress_type == 0 and (r.header_offset + 30 + n + e) % 4 == 0
print('ok      libraries are aligned for phones with 16 KB pages, resources as Android 11 asks')
PY
# A second copy: a new ID everywhere that two apps must differ, and the code's own names as they were.
d=$(aapt dump xmltree "$t/out4/base.apk" AndroidManifest.xml); b=$(aapt dump badging "$t/out4/base.apk" 2> /dev/null)
has() { echo "$d" | grep -qF "$1" || { echo "FAILED  the copy's manifest has no $1"; exit 1; }; }
for x in '"com.sample.game.remixplus"' '"com.sample.shared.remixplus"' '"com.sample.game.Main"' '"com.sample.game.Alias"' '"org.lib.Push"' '"com.sample.game.remixplus:push"' '"com.sample.game.remixplus.files;org.lib.files.remixplus"' '"com.sample.game.remixplus.permission.C2D"' '"org.lib.PERMISSION.remixplus"' '"android.permission.INTERNET"' '"com.sample.game.KEY"' '"Sample Remix"' 'injectLayers.enable'; do has "$x"; done
[ "$(echo "$d" | grep -c '"com.sample.game.remixplus.permission.C2D"')" = 3 ] && echo "$b" | grep -q "package: name='com.sample.game.remixplus'" && echo "$b" | grep -q "application-label:'Sample Remix'" || { echo "FAILED  the copy"; exit 1; }
aapt dump xmltree "$t/out4/split_1.apk" AndroidManifest.xml | grep -q 'package="com.sample.game.remixplus"' && aapt dump resources "$t/out4/base.apk" | grep -q 'name=com.sample.game.remixplus' && echo "ok      a copy next to the original has an ID, permissions and providers of its own"
# The code that lets a game start from the home screen.
for x in out6:com.sample.game out7:com.sample.game.remixplus; do
  d=$(aapt dump xmltree "$t/${x%%:*}/base.apk" AndroidManifest.xml | grep -A4 'E: provider')
  for y in '"remixplus.start.Starter"' "\"${x#*:}.remixplus.start\"" 'exported(0x01010010)=(type 0x12)0x0'; do echo "$d" | grep -qF "$y" || { echo "FAILED  the starter's provider has no $y: $d"; exit 1; }; done
  aapt dump badging "$t/${x%%:*}/base.apk" > /dev/null; zipalign -c -p 4 "$t/${x%%:*}/base.apk"; apksigner verify --min-sdk-version 29 "$t/${x%%:*}/base.apk"
done
echo "ok      games get the starter with a name of its own"
aapt dump xmltree "$t/out1/base.apk" AndroidManifest.xml | grep -q 'E: provider' && { echo "FAILED  a game without Java code got a provider that Android cannot create"; exit 1; }
# The script that copies saves with root, in a made-up phone.
mkdir -p "$t/bin" "$t/data/data/com.sample.game/shared_prefs" "$t/data/data/com.sample.game/cache" "$t/data/data/com.sample.game/files/com.sample.game dir" "$t/data/data/com.sample.game.remixplus/files" "$t/data/media/0/Android/data/com.sample.game/files"
for x in am restorecon chown; do printf '#!/bin/sh\n' > "$t/bin/$x"; chmod +x "$t/bin/$x"; done
echo save > "$t/data/data/com.sample.game/shared_prefs/com.sample.game.v2.playerprefs.xml"; echo a > "$t/data/data/com.sample.game/files/com.sample.game dir/x com.sample.game.dat"; echo old > "$t/data/data/com.sample.game.remixplus/files/old"; echo big > "$t/data/media/0/Android/data/com.sample.game/files/level"
# The whole app except its screen, with stand-in Android classes. JSON_JAR holds org.json, which Android has built in.
json=${JSON_JAR:-/usr/share/java/com.android.json.jar}
mkdir "$t/flow"
javac -nowarn -cp "$json" -d "$t/flow" $(find test/flow -name '*.java') $(ls src/remixplus/mobile/app/*.java | grep -v 'MainActivity\|StartActivity\|Keys')
PATH="$t/bin:$PATH" java -cp "$t/flow:$json" remixplus.mobile.app.FlowTest "$t"
echo "all app tests passed"
