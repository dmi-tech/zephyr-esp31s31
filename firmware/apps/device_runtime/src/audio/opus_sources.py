"""Take only portable, fixed-point sources from the pinned upstream release."""

import re
import sys
from pathlib import Path

root = Path(sys.argv[1])
units = []
for group, parts in (
    ("opus", ["OPUS"]),
    ("celt", ["CELT"]),
    ("silk", ["SILK", "SILK_FIXED"]),
):
    data = (root / f"{group}_sources.mk").read_text().replace("\\\n", " ")
    for part in parts:
        key = part.replace(group.upper(), group.upper() + "_SOURCES")
        line = re.search(rf"^{key} *= *(.+)$", data, re.MULTILINE)
        if not line:
            raise ValueError(key)
        for source in line[1].split():
            if not re.fullmatch(r"(?:src|silk|celt)/[a-zA-Z0-9_/]+\.c", source):
                raise ValueError(source)
            units.append(str(root / source))
print(";".join(units))
