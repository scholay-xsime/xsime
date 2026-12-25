#!/usr/bin/env bash
# Runs the suites on an Android device: an app of its own, with nothing but them in it.
#
#   device.sh apk <out.apk> <ABI>=<build folder>...     packs what CMake built with the NDK
#   device.sh run <apk> [suite...]                      installs it on the device adb finds and runs it
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
name=org.scholay.xsime.service.tests
if [[ "$1" == run ]]; then
  adb install -r -t -g "$2" > /dev/null
  shift 2
  said=$(adb shell am instrument -w -r -e suites "'$*'" "$name/org.scholay.xsime.service.TestInstrumentation" | tr -d '\r')
  printf '%s\n' "$said"
  adb uninstall "$name" > /dev/null
  grep -q ' tests, 0 failed' <<< "$said" && grep -q '^INSTRUMENTATION_CODE: -1' <<< "$said"
  exit
fi
out=$2
shift 2
tools=${ANDROID_HOME:?}/build-tools/36.0.0
android=$ANDROID_HOME/platforms/android-37.2/android.jar
export PATH=${JAVA_HOME:+$JAVA_HOME/bin:}$PATH
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/classes" "$work/assets/vectors"
find "$here/../../adapters/android/java" "$here/java" "$here/instrumentation" -name '*.java' ! -name JavaDevice.java -print0 |
  xargs -0 javac --release 11 -Xlint:all,-options,-removal,-deprecation,-classfile -Werror -cp "$android" -d "$work/classes"
find "$work/classes" -name '*.class' -print0 | xargs -0 "$tools/d8" --release --min-api 26 --lib "$android" --output "$work"
cp "$here"/../../../../docs/protocols/vectors/*.json "$work/assets/vectors/"
"$tools/aapt2" link -I "$android" --manifest "$here/AndroidManifest.xml" -A "$work/assets" -o "$work/bare.apk"
for one in "$@"; do
  mkdir -p "$work/lib/${one%%=*}"
  cp "${one#*=}/libxsime_service_tests.so" "$work/lib/${one%%=*}/"
done
(cd "$work" && python3 - <<'P'
import pathlib
import zipfile
with zipfile.ZipFile("bare.apk", "a") as package:
    package.write("classes.dex", compress_type=zipfile.ZIP_DEFLATED)
    for library in sorted(pathlib.Path("lib").rglob("*.so")):
        package.write(library, compress_type=zipfile.ZIP_STORED)
P
)
"$tools/zipalign" -P 16 -f 4 "$work/bare.apk" "$work/aligned.apk"
# A key for this one package. It is gone afterwards.
keytool -genkeypair -keystore "$work/key" -storepass android -alias test -keyalg EC -validity 2 -dname CN=test 2> /dev/null
"$tools/apksigner" sign --ks "$work/key" --ks-pass pass:android --out "$out" "$work/aligned.apk"
