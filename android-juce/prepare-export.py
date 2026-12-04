#!/usr/bin/env python3
"""Attach dependencies to the actual Projucer output, without replacing its platform code."""
from pathlib import Path
import os
base = Path(__file__).resolve().parent
app = base / 'Builds/Android/app'
cmake = app / 'CMakeLists.txt'
text = cmake.read_text()
assert 'set(BINARY_NAME "juce_jni")' in text
text += f'\ninclude("{base}/link-dependencies.cmake")\n'
cmake.write_text(text)
gradle = app / 'build.gradle'
text = gradle.read_text()
assert 'minSdkVersion(26)' in text and 'arm64-v8a' in text and '-O3' in text
vcpkg = base / 'vendor/vcpkg'
ndk = Path(os.environ['ANDROID_NDK_HOME'])
text += f'''
android.defaultConfig.externalNativeBuild.cmake {{
    arguments "-DCMAKE_TOOLCHAIN_FILE={vcpkg}/scripts/buildsystems/vcpkg.cmake",
              "-DVCPKG_CHAINLOAD_TOOLCHAIN_FILE={ndk}/build/cmake/android.toolchain.cmake",
              "-DVCPKG_TARGET_TRIPLET=arm64-android-proto",
              "-DVCPKG_OVERLAY_TRIPLETS={base}/triplets",
              "-DVCPKG_MANIFEST_DIR={base}",
              "-DVCPKG_INSTALLED_DIR={base}/vcpkg_installed"
}}
'''
gradle.write_text(text)
(base / 'Builds/Android/local.properties').write_text('sdk.dir=' + os.environ['ANDROID_HOME'] + '\n')
