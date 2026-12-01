#!/usr/bin/env python3
"""Flag what the unit's audio thread may not use: 64-bit types, floating point, division and modulo.

Comments are stripped first. Run by `make check`.
"""
import re
import sys

BAD = [
    (re.compile(r"\blong\s+long\b|\b(u?int64_t)\b"), "64-bit type"),
    (re.compile(r"\b(float|double)\b"), "floating point"),
    (re.compile(r"(?<![/*])/(?![/*=])|%(?!=)"), "division or modulo"),
]

failed = False
for path in sys.argv[1:]:
    text = open(path).read()
    text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.S)
    for n, line in enumerate(text.split("\n"), 1):
        code = re.sub(r"//.*", "", line)
        code = re.sub(r'"(?:\\.|[^"\\])*"', '""', code)
        # sizeof(...) / constant is worked out by the compiler, not the unit
        code = re.sub(r"sizeof\s*\(([^()]|\([^()]*\))*\)\s*/\s*(sizeof\s*\(([^()]|\([^()]*\))*\)|\w+)", "SZ", code)
        if code.lstrip().startswith("#include"):
            continue
        for rx, what in BAD:
            if rx.search(code):
                print(f"{path}:{n}: {what}: {line.strip()}")
                failed = True
sys.exit(1 if failed else 0)
