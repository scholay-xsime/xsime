#!/usr/bin/env bash
# Runs the suites through the Java of this computer: jvm.sh <build folder made with -DXSIME_SERVICE_JNI=ON> [suite...]
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
build=$(cd "$1" && pwd)
shift
bin=${JAVA_HOME:+$JAVA_HOME/bin/}
mkdir -p "$build/classes"
find "$here/../../adapters/android/java" "$here/java" -name '*.java' ! -name KeystoreSecrets.java -print0 |
  xargs -0 "${bin}javac" --release 11 -Xlint:all,-options,-removal,-deprecation -Werror -d "$build/classes"
"${bin}java" -Xcheck:jni -cp "$build/classes" org.scholay.xsime.service.ServiceCoreTests "$build/libxsime_service_tests.so" "$@"
