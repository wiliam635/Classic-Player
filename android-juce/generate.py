#!/usr/bin/env python3
"""Generate the Projucer project from the desktop's explicit source/resource lists."""
from pathlib import Path
import hashlib
import re
import zipfile
import xml.etree.ElementTree as E

base = Path(__file__).resolve().parent
root = base.parent
cmake = (root / 'CMakeLists.txt').read_text()
def block(start):
    return cmake.split(start, 1)[1].split(')', 1)[0]
def paths(text):
    return re.findall(r'"([^"]+)"|([^\s"]+)', text)
sources = [a or b for a, b in paths(block('target_sources(ClassicPlayer PRIVATE'))]
sources += ['Source/NativeStandaloneApp.cpp']
sources += ['third_party/miniz/' + n for n in ['miniz.c', 'miniz_zip.c', 'miniz_tdef.c', 'miniz_tinfl.c']]
assets = [a or b for a, b in paths(block('juce_add_binary_data(ClassicPlayerAssets').split('SOURCES', 1)[1])]
# Bundle the same factory samples; Android extracts them into private storage.
with zipfile.ZipFile(base / 'factory-pads.zip', 'w', zipfile.ZIP_STORED) as archive:
    for file in sorted((root / 'Resources/ContinuousPads').glob('*.flac')):
        archive.write(file, file.name)
assets.append('android-juce/factory-pads.zip')
p = E.Element('JUCERPROJECT', id='ClProto', name='Classic Player Proto', projectType='audioplug',
    version='3.1.0', companyName='Classic Keys', bundleIdentifier='com.classickeys.classicplayer.proto',
    pluginName='Classic Player Proto', pluginManufacturer='Classic Keys', pluginManufacturerCode='ClKy',
    pluginCode='ClPl', pluginFormats='buildStandalone', pluginCharacteristicsValue='pluginIsSynth,pluginWantsMidiIn',
    cppLanguageStandard='20', binaryDataNamespace='ClassicPlayerAssets', useAppConfig='1',
    jucerFormatVersion='1', defines='CLASSIC_PLAYER_VERSION=\"3.1.0\" CLASSIC_PLAYER_UPDATE_FEED_URL=\"\" MINIZ_NO_ZLIB_COMPATIBLE_NAMES=1 MINIZ_NO_STDIO=1 MINIZ_NO_TIME=1 JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=1')
g = E.SubElement(p, 'MAINGROUP', id='main', name='Classic Player Proto')
for f in sources + assets:
    assert (root / f).is_file(), f
    E.SubElement(g, 'FILE', id=hashlib.sha256(f.encode()).hexdigest()[:12], name=Path(f).name,
                 file='../' + f, compile='1' if f in sources and Path(f).suffix in ('.cpp', '.cc', '.c') else '0',
                 resource='1' if f in assets else '0')
exports = E.SubElement(p, 'EXPORTFORMATS')
a = E.SubElement(exports, 'ANDROIDSTUDIO', targetFolder='Builds/Android',
    androidMinimumSDK='26', androidTargetSDK='35', androidScreenOrientation='landscape',
    androidInternetNeeded='1', androidExternalWriteNeeded='0', androidReadMediaAudioPermission='0',
    androidReadMediaImagesPermission='0', androidReadMediaVideoPermission='0', androidPushNotifications='0',
    androidKeyStore='../../../proto-debug.keystore', androidKeyStorePass='android',
    androidKeyAlias='androiddebugkey', androidKeyAliasPass='android',
    androidCustomAppBuildGradleContent='java.toolchain.languageVersion = JavaLanguageVersion.of(17)')
configs = E.SubElement(a, 'CONFIGURATIONS')
E.SubElement(configs, 'CONFIGURATION', name='Release', isDebug='0', optimisation='3',
    androidArchitectures='arm64-v8a', headerPath='include;../third_party/msfa;../third_party/miniz')
mods = E.SubElement(p, 'MODULES')
mp = E.SubElement(a, 'MODULEPATHS')
modules = ['juce_core', 'juce_events', 'juce_data_structures', 'juce_graphics', 'juce_gui_basics',
           'juce_gui_extra', 'juce_audio_basics', 'juce_audio_devices', 'juce_audio_formats',
           'juce_audio_processors_headless', 'juce_audio_processors', 'juce_audio_utils', 'juce_audio_plugin_client', 'juce_dsp']
for m in modules:
    E.SubElement(mods, 'MODULE', id=m, showAllCode='1', useLocalCopy='0', useGlobalPath='0')
    E.SubElement(mp, 'MODULEPATH', id=m, path='vendor/JUCE/modules')
E.SubElement(p, 'JUCEOPTIONS', JUCE_WEB_BROWSER='0', JUCE_USE_CURL='0', JUCE_PLUGINHOST_VST3='0',
             JUCE_PLUGINHOST_AU='0', JUCE_ASIO='0', JUCE_VST3_CAN_REPLACE_VST2='0', JUCE_USE_ANDROID_OBOE='1')
E.indent(p)
E.ElementTree(p).write(base / 'ClassicPlayerProto.jucer', encoding='UTF-8', xml_declaration=True)
print(f'Generated project: {len(sources)} desktop source/header entries, {len(assets)} assets')
