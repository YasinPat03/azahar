#!/bin/bash -e

# Runs the unit tests on an attached ARM64 Android device.
# Tests on a PC never reach the ARM64 JIT backends, so run this after changing one of those.
# Needs no game files, firmware or installed app.
#
# Usage: tools/android-device-tests.sh [test filter...]
#   Build the app first with src/android/gradlew, which configures the build this reuses.
#   Set ANDROID_SERIAL to choose between several devices.

cd "$(dirname "$0")/.."

SDK="${ANDROID_HOME:?Set ANDROID_HOME to the Android SDK}"
BUILD_DIR=$(ls -td src/android/app/.cxx/*/*/arm64-v8a 2>/dev/null | head -n 1)
if [ -z "$BUILD_DIR" ]; then
    echo "No ARM64 build found. Run: cd src/android && ./gradlew assembleVanillaRelWithDebInfoLite" >&2
    exit 1
fi

cmake --build "$BUILD_DIR" --target tests
TESTS=$(find "$BUILD_DIR/bin" -name tests -type f | head -n 1)

# Git Bash would otherwise rewrite the device paths
export MSYS_NO_PATHCONV=1
ADB="$SDK/platform-tools/adb"
REMOTE_DIR=/data/local/tmp/azahar-tests

trap '"$ADB" shell rm -r "$REMOTE_DIR"' EXIT
"$ADB" shell mkdir -p "$REMOTE_DIR"
"$ADB" push "$TESTS" "$REMOTE_DIR/tests"
"$ADB" shell "cd $REMOTE_DIR && chmod +x tests && ./tests ${*@Q}"
