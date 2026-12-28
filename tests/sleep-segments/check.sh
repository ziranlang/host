#!/bin/bash
# Subscribe through Play services on the Moto. Use --build-only to avoid the phone.
set -euo pipefail
cd "$(dirname "$0")/../.."
sdk=${ANDROID_HOME:-$HOME/Android/Sdk}
tools=$sdk/build-tools/35.0.0
platform=$sdk/platforms/android-36/android.jar
ndk=$sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/linux-x86_64/bin
gradle=$HOME/.gradle/caches/modules-2/files-2.1
out=$(mktemp -d "$TMPDIR/sleep-segments.XXXXXXXX")
trap 'rm -rf "$out"' EXIT
"$ndk/armv7a-linux-androideabi26-clang" -std=c99 -Wall -Werror -I../../src -I.. \
    -c sleep-segments/native.c -o "$out/native.o"
"$ndk/llvm-nm" "$out/native.o" | grep ' T zx_sleep_segments_prepare$'
# These are the versions Gradle resolves for kryon/sleep.
libraries=()
resources=()
for coordinate in com.google.android.gms/play-services-{location/19.0.0,base/18.5.0,basement/18.4.0,tasks/18.2.0,places-placereport/17.0.0} \
    androidx.core/core/1.2.0 androidx.fragment/fragment/1.1.0; do
    name=$(cut -d/ -f2 <<<"$coordinate")
    archive=$(find "$gradle/$coordinate" -name '*.aar' -print -quit)
    [[ -n $archive ]] || { echo "Missing $coordinate in the Gradle cache" >&2; exit 1; }
    mkdir -p "$out/library/$name"
    unzip -q "$archive" -d "$out/library/$name"
    cp "$out/library/$name/classes.jar" "$out/$name.jar"
    libraries+=("$out/$name.jar")
    if [[ $name == play-services-base* ]]; then
        "$tools/aapt2" compile --dir "$out/library/$name/res" -o "$out/$name.zip"
        resources+=("$out/$name.zip")
    fi
done
for coordinate in androidx.collection/collection/1.1.0; do
    archive=$(find "$gradle/$coordinate" -name '*.jar' ! -name '*-sources.jar' -print -quit)
    [[ -n $archive ]] || { echo "Missing $coordinate in the Gradle cache" >&2; exit 1; }
    libraries+=("$archive")
done
classpath=$platform$(printf ':%s' "${libraries[@]}")
mkdir "$out/apk" "$out/classes" "$out/r"
"$tools/aapt2" link -I "$platform" --manifest tests/sleep-segments/AndroidManifest.xml --java "$out/r" \
    --extra-packages com.google.android.gms.common:com.google.android.gms.base -o "$out/test.apk" \
    "${resources[@]}"
javac -J-XX:ActiveProcessorCount=1 -J-Xmx256m --release 11 -nowarn -classpath "$classpath" -d "$out/classes" \
    ../../android/java/com/ziran/app/*.java $(find "$out/r" -name '*.java')
javac -J-XX:ActiveProcessorCount=1 -J-Xmx256m --release 11 -Xlint:all,-options,-classfile -Werror \
    -classpath "$classpath:$out/classes" -d "$out/classes" broadcasts/java/Broadcasts.java \
    sleep-segments/java/SleepSegments.java tests/sleep-segments/SegmentsTest.java
"$tools/d8" --thread-count 2 --min-api 26 --lib "$platform" --output "$out/apk" \
    $(find "$out/classes" -name '*.class') "${libraries[@]}"
zip -qj "$out/test.apk" "$out"/apk/classes*.dex
"$tools/zipalign" 4 "$out/test.apk" "$out/aligned.apk"
export ANDROID_DEBUG_STORE_PASSWORD=android
"$tools/apksigner" sign --ks "$HOME/.android/debug.keystore" --ks-pass env:ANDROID_DEBUG_STORE_PASSWORD \
    --out "$out/signed.apk" "$out/aligned.apk"
"$tools/apksigner" verify "$out/signed.apk"
if [[ ${1:-} == --build-only ]]; then exit 0; fi
[[ $# == 0 ]]
package=com.ziran.segments.test
moto=(adb -s ZE2223BQZT)
exec 9>"$HOME/.cache/harmony/moto.lock"
flock -w 600 9
[[ $("${moto[@]}" shell getprop ro.serialno) == ZE2223BQZT ]]
installed=$("${moto[@]}" shell pm list packages "$package")
[[ -z $installed ]]
"${moto[@]}" install "$out/signed.apk"
trap 'rm -rf "$out"; "${moto[@]}" uninstall "$package" || exit 1' EXIT
timeout 90 "${moto[@]}" shell am instrument -w -r "$package/.SegmentsTest" | tee "$out/result"
grep -Fx 'INSTRUMENTATION_RESULT: stream=PASS sleep segments' "$out/result"
grep -Fx 'INSTRUMENTATION_CODE: -1' "$out/result"
