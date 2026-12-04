#!/usr/bin/env python3
from pathlib import Path
import sys
import xml.etree.ElementTree as E
import zipfile
apk = Path(sys.argv[1])
a = '{http://schemas.android.com/apk/res/android}'
manifest = E.parse(str(apk) + '.manifest.xml').getroot()
assert manifest.get('package') == 'com.classickeys.classicplayer.proto'
assert manifest.find('uses-sdk').get(a + 'minSdkVersion') == '26'
assert any(x.get(a + 'screenOrientation') in ('landscape', 'userLandscape')
           for x in manifest.findall('application/activity'))
with zipfile.ZipFile(apk) as archive:
    abis = {name.split('/')[1] for name in archive.namelist() if name.startswith('lib/') and name.endswith('.so')}
    assert abis == {'arm64-v8a'}, abis
print('Verified APK application ID, minimum SDK, landscape orientation and arm64 ABI')
