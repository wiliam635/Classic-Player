#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
export ANDROID_NDK_HOME="$ANDROID_HOME/ndk/28.1.13356709"
export ANDROID_NDK_ROOT="$ANDROID_NDK_HOME"
sdkmanager 'platforms;android-35' 'build-tools;35.0.0' 'ndk;28.1.13356709' 'cmake;3.22.1'
mkdir -p vendor
git clone --branch 9.0.0 --depth 1 https://github.com/juce-framework/JUCE.git vendor/JUCE
# Fail if this JUCE release no longer documents the selected build route.
rg 'Android targets are not currently supported' 'vendor/JUCE/docs/CMake API.md'
rg 'StandalonePlugIn' vendor/JUCE/extras/Projucer/Source/ProjectSaving/jucer_ProjectExport_Android.h
git clone https://github.com/microsoft/vcpkg.git vendor/vcpkg
git -C vendor/vcpkg checkout --detach 39344dff01c5a5a0134caf2624cdd492f05d30ea
vendor/vcpkg/bootstrap-vcpkg.sh -disableMetrics
vendor/vcpkg/vcpkg install --triplet arm64-android-proto --overlay-triplets=triplets --x-install-root="$PWD/vcpkg_installed"
{
    git -C vendor/JUCE rev-parse HEAD
    git -C vendor/vcpkg rev-parse HEAD
    cat vcpkg.json
    cat vcpkg_installed/vcpkg/status
    # Ports at this immutable baseline contain official source URLs and SHA512.
    cat vendor/vcpkg/ports/fluidsynth/vcpkg.json
    cat vendor/vcpkg/ports/fluidsynth/portfile.cmake
    cat vendor/vcpkg/ports/openssl/vcpkg.json
    cat vendor/vcpkg/ports/openssl/portfile.cmake
} > dependency-lock.txt
cmake -S vendor/JUCE -B vendor/juce-host -G Ninja -DJUCE_BUILD_EXTRAS=ON -DJUCE_BUILD_EXAMPLES=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build vendor/juce-host --target Projucer -j2
python3 generate.py
vendor/juce-host/extras/Projucer/Projucer_artefacts/Release/Projucer --resave ClassicPlayerProto.jucer
# Generate only a new disposable prototype key in the CI checkout.
keytool -genkeypair -noprompt -keystore proto-debug.keystore -storetype JKS -storepass android -keypass android -alias androiddebugkey -keyalg RSA -keysize 2048 -validity 10000 -dname 'CN=Android Debug,O=Android,C=US'
python3 prepare-export.py
cd Builds/Android
./gradlew --no-daemon --console=plain assembleRelease --stacktrace
while IFS= read -r apk; do
    "$ANDROID_HOME/build-tools/35.0.0/apksigner" verify --verbose --print-certs "$apk"
    "$ANDROID_HOME/cmdline-tools/latest/bin/apkanalyzer" manifest print "$apk" > "$apk.manifest.xml"
    python3 ../../verify-apk.py "$apk"
done < <(find app/build/outputs/apk -name '*.apk' -type f)
