from pathlib import Path
import sys
out=Path(sys.argv[1]);out.mkdir(parents=True,exist_ok=True)
source=Path('../classic-ep-engine/Source/ClassicB3')
h=(source/'OrganEngine.h').read_text().replace('#include <juce_data_structures/juce_data_structures.h>','')
h='\n'.join(l for l in h.splitlines() if 'ValueTree' not in l)+'\n'
s=(source/'OrganEngine.cpp').read_text();a=s.index('juce::ValueTree OrganEngine::toValueTree');b=s.index('int OrganEngine::wheelFor',a);s=s[:a]+s[b:]
# Fail on DSP drift; only persistence is removed, never numerical code.
assert s==Path('android/app/src/main/cpp/b3/OrganEngine.cpp').read_text()
(out/'DesktopOrgan.h').write_text(h.replace('OrganEngine','DesktopOrgan'))
(out/'DesktopOrgan.cpp').write_text(s.replace('"OrganEngine.h"','"DesktopOrgan.h"').replace('OrganEngine','DesktopOrgan'))
