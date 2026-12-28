#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../.."
sdk=${ANDROID_HOME:-$HOME/Android/Sdk}
tools=$sdk/build-tools/35.0.0
platform=$sdk/platforms/android-36/android.jar
ndk=$sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/linux-x86_64/bin
out=$(mktemp -d "$TMPDIR/activity-results.XXXXXXXX")
trap 'rm -rf "$out"' EXIT
"$ndk/armv7a-linux-androideabi26-clang" -std=c99 -Wall -Werror -I../../src -I.. \
    -c activity-results/native.c -o "$out/native.o"
"$ndk/llvm-nm" "$out/native.o" | grep ' T zx_activity_results_prepare$'
"$ndk/armv7a-linux-androideabi26-clang" -std=c99 -Wall -Werror -I../../src -I.. -c content-access/native.c -o "$out/content.o"
"$ndk/llvm-nm" "$out/content.o" | grep " T zx_content_access_prepare$"
javac -J-XX:ActiveProcessorCount=1 -J-Xmx256m --release 11 -Xlint:all,-options -Werror \
    -classpath "$platform" -d "$out" ../../android/java/com/ziran/app/{BroadcastMessage,MainThread,ResultHost,ResultActivity,ZxRuntimeThread}.java \
    activity-results/java/ActivityResults.java content-access/java/ContentAccess.java tests/activity-results/{ActivityResultsTest,ContentAccessTest}.java
if [[ ${1:-} == --compile-only ]]; then exit 0; fi
"$tools/d8" --thread-count 1 --min-api 26 --lib "$platform" --output "$out" \
    "$out"/com/ziran/{app,modules}/*.class
"$tools/aapt2" link -I "$platform" --manifest tests/activity-results/AndroidManifest.xml -o "$out/test.apk"
zip -qj "$out/test.apk" "$out/classes.dex"
"$tools/zipalign" 4 "$out/test.apk" "$out/aligned.apk"
export ANDROID_DEBUG_STORE_PASSWORD=android
"$tools/apksigner" sign --ks "$HOME/.android/debug.keystore" --ks-pass env:ANDROID_DEBUG_STORE_PASSWORD \
    --out "$out/signed.apk" "$out/aligned.apk"
"$tools/apksigner" verify "$out/signed.apk"
if [[ ${1:-} == --build-only ]]; then exit 0; fi
[[ $# == 0 ]]
package=com.ziran.activityresults.test
moto=(adb -s ZE2223BQZT)
exec 9>"$HOME/.cache/harmony/moto.lock"
flock -w 600 9
[[ $("${moto[@]}" shell getprop ro.serialno) == ZE2223BQZT ]]
installed=$("${moto[@]}" shell pm list packages "$package")
[[ -z $installed ]]
"${moto[@]}" install "$out/signed.apk"
trap 'rm -rf "$out"; "${moto[@]}" uninstall "$package" || exit 1' EXIT
timeout 60 "${moto[@]}" shell am instrument -w -r "$package/com.ziran.modules.ActivityResultsTest" | tee "$out/result"
grep -Fx 'INSTRUMENTATION_RESULT: stream=PASS activity results' "$out/result"
grep -Fx 'INSTRUMENTATION_RESULT: bars=PASS' "$out/result"
grep -Fx 'INSTRUMENTATION_CODE: -1' "$out/result"
