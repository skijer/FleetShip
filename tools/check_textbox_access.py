"""Fails when engine code outside the message system touches the textbox buffer directly.

A vanilla textbox can be replaced, but only through custom-message (CustomMessage, LoadIntoFont), which keeps
OTR translation files in charge of the text. Mods are not scanned: they use the ModApi message calls.
"""

import argparse
import re
import sys
from pathlib import Path

GITHUB = Path(__file__).resolve().parents[2]
SOURCE_SUFFIXES = {".c", ".cpp", ".h", ".hpp", ".inc"}
TEXTBOX_BUFFER = re.compile(r"font(\.|->)msgBuf|\bmsgBufWide\b|\bmsgBuf\.(schar|wchar)\b")

GAMES = {
    "oot": {
        "root": GITHUB / "Shipwright-unbound",
        "scanned": ["soh/src", "soh/soh", "soh/include"],
        "allowed": [
            "soh/src/code/z_message_PAL.c",
            "soh/src/code/z_kanfont.c",
            "soh/soh/Enhancements/custom-message/",
            "soh/soh/Enhancements/debugger/MessageViewer.cpp",
            "soh/include/",
        ],
    },
    "mm": {
        "root": GITHUB / "2ship" / "2ship-unbound-modapi",
        "scanned": ["mm/src", "mm/2s2h", "mm/include"],
        "allowed": [
            "mm/src/code/z_message.c",
            "mm/src/code/z_message_nes.c",
            "mm/src/code/z_message_staff.c",
            "mm/2s2h/CustomMessage/",
            "mm/include/",
        ],
    },
}


def strip_line_comment(line):
    return line.split("//", 1)[0]


def is_allowed(relative_path, allowed):
    return any(relative_path == entry or (entry.endswith("/") and relative_path.startswith(entry)) for entry in allowed)


def find_violations(game):
    root = game["root"]
    violations = []
    for scanned in game["scanned"]:
        for path in sorted((root / scanned).rglob("*")):
            if path.suffix not in SOURCE_SUFFIXES or not path.is_file():
                continue
            relative_path = path.relative_to(root).as_posix()
            if is_allowed(relative_path, game["allowed"]):
                continue
            lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
            for number, line in enumerate(lines, start=1):
                if TEXTBOX_BUFFER.search(strip_line_comment(line)):
                    violations.append(f"{relative_path}:{number}: {line.strip()}")
    return violations


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", choices=(*GAMES, "both"), default="both")
    args = parser.parse_args()

    names = list(GAMES) if args.game == "both" else [args.game]
    failures = 0
    for name in names:
        violations = find_violations(GAMES[name])
        failures += len(violations)
        for violation in violations:
            print(f"[{name}] {violation}")
        print(f"[{name}] {len(violations)} direct textbox buffer accesses outside custom-message")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
