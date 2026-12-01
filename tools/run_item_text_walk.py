"""Runs fleet-test --item-text-walk: every custom item's get-item and C-up textbox in one game, photographed box by box.

The walk needs the test mod installed in that game's mods folder. Output lands in <install>/logs/fleet-item-text-walk-<game>:
index.html (gallery, flagged boxes outlined in red), boxes.jsonl and item_text_report.md (line widths per text).
"""

import argparse
import datetime
import subprocess
import sys
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
FLEET_ROOT = TOOLS.parent


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", choices=("oot", "mm"), default="oot")
    parser.add_argument("--install", type=Path, default=FLEET_ROOT / "x64" / "Release")
    parser.add_argument("--seed", type=Path, default=TOOLS / "enemy_spawns" / "no-souls-vanilla.json")
    parser.add_argument("--work", type=Path, default=FLEET_ROOT / "build" / "item-text-walk")
    args = parser.parse_args()

    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    session = (args.work / "sessions" / stamp).resolve()
    session.mkdir(parents=True, exist_ok=True)
    install = args.install.resolve()
    command = [str(install / "fleet-test.exe"), "--oot", "Ship", "--mm", "2Ship", "--seed", str(args.seed.resolve()),
               "--session", str(session), "--slot", "0", "--smoke", "120", "--hidden", "1",
               "--item-text-walk", args.game]
    result = subprocess.run(command, cwd=install)
    print(f"gallery: {install / 'logs' / f'fleet-item-text-walk-{args.game}' / 'index.html'}", flush=True)
    return result.returncode


if __name__ == "__main__":
    sys.exit(main())
