"""Keep Java persistence/UI ranges in agreement with the native 49-control ABI."""
from pathlib import Path
import re

root = Path(__file__).resolve().parents[2]
cpp = (root / 'app/src/main/cpp/ep/AppParams.h').read_text()
java = (root / 'app/src/main/java/com/classickeys/classicplayer/MainActivity.java').read_text()
rows = re.findall(r'X\((\w+),\s*"([^"]+)",\s*([\-\d.]+)f,\s*([\-\d.]+)f,\s*([\-\d.]+)f,\s*([\-\d.]+)f\)', cpp)
assert len(rows) == 49
names = re.search(r'EP_PANEL_NAMES=\{([^}]+)\}', java).group(1)
assert re.findall(r'"([^"]+)"', names) == [r[1] for r in rows]
for name, index in [('MIN', 2), ('MAX', 3), ('DEFAULT', 4), ('STEP', 5)]:
    values = re.search(r'EP_PANEL_' + name + r'=\{([^}]+)\}', java).group(1)
    assert [float(v.strip().removesuffix('f')) for v in values.split(',')] == [float(r[index]) for r in rows], name
assert 'EP_COUNT=55' in java
print('PASS: Java/native Rhodes parameter names, ranges, defaults and steps (6 + 49)')
