#!/usr/bin/env bash
set -e
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT="${SPK_ROOT:-$(cd "$SCRIPT_DIR/../.." && pwd)}"
cd "$ROOT"
SDK="${ANDROID_SDK:-$HOME/Android/Sdk}"
JAR="$SDK/platforms/android-36/android.jar"
rm -rf app/build/classes app/build/dex
mkdir -p app/build/classes app/build/dex
find app/src/main/java -name '*.java' | sort > app/build/sources.txt
javac -source 17 -target 17 -encoding UTF-8 -Xlint:-options -nowarn \
  -classpath "$JAR" -d app/build/classes @app/build/sources.txt
D8_BIN="$SDK/build-tools/36.0.0/d8"
if [ ! -x "$D8_BIN" ]; then D8_BIN="d8"; fi
"$D8_BIN" --lib "$JAR" --min-api 24 --output app/build/dex \
  $(find app/build/classes -name '*.class' | sort)
ls -la app/build/dex/classes.dex
