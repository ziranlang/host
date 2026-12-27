#!/bin/bash
# Run on a dedicated test package. Use --build-only to avoid contacting a device.
set -euo pipefail
cd "$(dirname "$0")/../.."
python3 - <<'PYTHON'
import json
from pathlib import Path
from xml.etree import ElementTree

service = json.loads(Path('gatt/service.json').read_text())
assert service['prepare'] == 'zx_gatt_prepare'
assert 'gatt/' in json.loads(Path('zx-package.json').read_text())['hosts']['include']
android = service['android']
assert android['sources'] == ['native.c'] and android['java'] == ['java/Gatt.java']
manifest = ElementTree.parse('tests/gatt/AndroidManifest.xml')
permissions = {node.attrib['{http://schemas.android.com/apk/res/android}name']
               for node in manifest.findall('uses-permission')}
assert set(android['permissions']) == permissions == {
    'android.permission.BLUETOOTH', 'android.permission.BLUETOOTH_CONNECT'}
PYTHON
sdk=${ANDROID_HOME:-$HOME/Android/Sdk}
tools=$sdk/build-tools/36.0.0
platform=$sdk/platforms/android-36/android.jar
ndk=$sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/linux-x86_64/bin
out=$(mktemp -d "$TMPDIR/gatt.XXXXXXXX")
trap 'rm -rf "$out"' EXIT
"$ndk/armv7a-linux-androideabi26-clang" -std=c99 -Wall -Werror -I../../src -I.. \
    -c gatt/native.c -o "$out/native.o"
"$ndk/llvm-nm" "$out/native.o" | grep ' T zx_gatt_prepare$'
javac -J-XX:ActiveProcessorCount=1 -J-Xmx128m -source 8 -target 8 -Xlint:all,-options -Werror \
    -bootclasspath "$platform" -d "$out" gatt/java/Gatt.java tests/gatt/GattTest.java
"$tools/d8" --thread-count 1 --min-api 26 --lib "$platform" --output "$out" \
    "$out"/com/ziran/modules/*.class "$out"/com/ziran/gatt/test/*.class
"$tools/aapt2" link -I "$platform" --manifest tests/gatt/AndroidManifest.xml -o "$out/test.apk"
zip -qj "$out/test.apk" "$out/classes.dex"
"$tools/zipalign" 4 "$out/test.apk" "$out/aligned.apk"
export ANDROID_DEBUG_STORE_PASSWORD=android
"$tools/apksigner" sign --ks "$HOME/.android/debug.keystore" --ks-pass env:ANDROID_DEBUG_STORE_PASSWORD \
    --out "$out/signed.apk" "$out/aligned.apk"
"$tools/apksigner" verify "$out/signed.apk"
if [[ ${1:-} == --build-only ]]; then
    exit 0
fi
[[ $# == 0 ]]
package=com.ziran.gatt.test
moto=(adb -s ZE2223BQZT)
exec 9>"$HOME/.cache/harmony/moto.lock"
flock -w 600 9
[[ $("${moto[@]}" shell getprop ro.serialno) == ZE2223BQZT ]]
installed=$("${moto[@]}" shell pm list packages "$package")
[[ -z $installed ]]
"${moto[@]}" install "$out/signed.apk"
trap 'rm -rf "$out"; "${moto[@]}" uninstall "$package" || exit 1' EXIT
timeout 60 "${moto[@]}" shell am instrument -w -r "$package/.GattTest" | tee "$out/result"
grep -Fx 'INSTRUMENTATION_RESULT: stream=PASS GATT readiness and rejection' "$out/result"
grep -Fx 'INSTRUMENTATION_CODE: -1' "$out/result"
