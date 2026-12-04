#!/usr/bin/env bash
# The emulator action launches script lines in separate shells. Keep the test
# exit status and artifact collection in one process, including on test failure.
set -uo pipefail
mkdir -p android-test-artifacts
adb logcat -c
result=0
gradle --no-daemon -p android -PtestAbis=x86_64 :app:connectedDebugAndroidTest || result=$?
adb logcat -d > android-test-artifacts/logcat.txt || true
adb pull /sdcard/Android/data/com.classickeys.classicplayer/files/audio-regression android-test-artifacts/ || true
bash android/check-rotation.sh > android-test-artifacts/rotation.txt 2>&1 || result=$?
cat android-test-artifacts/rotation.txt
# Publica o nome das falhas como anotação (legível sem baixar o log).
if [ "$result" -ne 0 ]; then
  grep -h -A3 "<failure" android/app/build/outputs/androidTest-results/connected/*.xml android/app/build/outputs/androidTest-results/connected/*/*.xml 2>/dev/null | head -12 | sed 's/^/::error::/'
  grep -h -B1 "<failure" android/app/build/outputs/androidTest-results/connected/*.xml android/app/build/outputs/androidTest-results/connected/*/*.xml 2>/dev/null | grep "<testcase" | head -8 | sed 's/^/::error::/'
  grep -iv "PASS\|OK" android-test-artifacts/rotation.txt 2>/dev/null | tail -3 | sed 's/^/::error::rotacao: /'
fi
exit "$result"
