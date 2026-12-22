#!/usr/bin/env python3
"""Report literal app colours until the app migration is complete.

Run from any directory. The release workflow can use this next to i18n-check.py
once all apps have moved to tv.h. Keep exceptions tied to a specific meaning.
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
# The electricity chart encodes the relative cost of each hour.
ALLOWED = {
    ("electricity", "EL_GREEN", "52,199,89"),
    ("electricity", "EL_YELLOW", "255,196,54"),
    ("electricity", "EL_RED", "255,84,72"),
}
COMMENTS_AND_STRINGS = re.compile(r'''/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*' ''', re.S | re.X)
NUMBER = r"(?:0[xX][a-fA-F0-9]+|[0-9]+)"
RGB = re.compile(r"\bRGBA?\s*\(\s*(" + NUMBER + r"(?:\s*,\s*" + NUMBER + r"){2})\s*[,)]")
INIT = re.compile(r"(?:\bColor\s+\w+\s*=|\(Color\)|\bNOTA_API\b[^;]*?ICON_\w+\s*,)\s*\{\s*" + NUMBER + r"\s*,\s*" + NUMBER + r"\s*,")


def violations(path):
    code = COMMENTS_AND_STRINGS.sub(lambda m: " " + "\n" * m[0].count("\n"), path.read_text())
    for pattern in (RGB, INIT):
        for match in pattern.finditer(code):
            before = code[:match.start()]
            define = re.fullmatch(r"\s*#define\s+(\w+)\s+", before.split("\n")[-1])
            if pattern is RGB and define:
                triple = re.sub(r"\s", "", match[1])
                if (path.parent.name, define[1], triple) in ALLOWED:
                    continue
            yield before.count("\n") + 1


def main():
    failed = False
    for path in sorted((ROOT / "src/apps").glob("*/*.[ch]")):
        for line in sorted(set(violations(path))):
            print(f"{path.relative_to(ROOT)}:{line}: use the shared palette or document a semantic colour")
            failed = True
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
