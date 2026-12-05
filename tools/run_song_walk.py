"""Runs fleet-test --song-walk on a seed whose warp songs and Song of Soaring carry hint texts.

The walk opens every warp song textbox in OoT and the Soaring engraving in MM, travels with the songs across both
games, and fails any textbox that prints a placeholder such as "No Hint". Results land in
<install>/logs/fleet-song-walk.jsonl. Both games need the item_drop_tester mod installed.
"""

import argparse
import datetime
import subprocess
import sys
from pathlib import Path

from run_pool_regression import MM, OOT, read_json, run_generator, write_json

TOOLS = Path(__file__).resolve().parent
FLEET_ROOT = TOOLS.parent
HINTED_SONGS = {
    "oot": {OOT + "ShuffleWarpSongs": 1, OOT + "WarpSongText": 1},
    "mm": {MM + "RO_HINTS_SONG_OF_SOARING": 1},
}


def build_settings(base_seed):
    settings = {game: {"settings": {**base_seed[game]["settings"], **HINTED_SONGS[game]}} for game in HINTED_SONGS}
    settings["oot"]["enabledTricks"] = base_seed["oot"].get("enabledTricks", [])
    settings["goal"] = base_seed["goal"]
    settings["startingGame"] = base_seed["startingGame"]
    return settings


def generate_seed(install, work, base_seed, seed_number):
    settings_path = work / "settings.json"
    write_json(settings_path, build_settings(read_json(base_seed)))
    seed_path = work / f"{seed_number}.json"
    seed_path.unlink(missing_ok=True)
    run_generator(install, ["--settings", settings_path, "--seed", seed_number, "--out", seed_path],
                  work / f"{seed_number}.log")
    if not seed_path.exists():
        raise RuntimeError(f"seed generation failed, see {work / f'{seed_number}.log'}")
    return seed_path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--install", type=Path, default=FLEET_ROOT / "x64" / "Release")
    parser.add_argument("--base-seed", type=Path, default=TOOLS / "enemy_spawns" / "no-souls-vanilla.json")
    parser.add_argument("--seed-number", type=int, default=4242)
    parser.add_argument("--work", type=Path, default=FLEET_ROOT / "build" / "song-walk")
    args = parser.parse_args()

    install = args.install.resolve()
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    session = (args.work / "sessions" / stamp).resolve()
    session.mkdir(parents=True, exist_ok=True)
    seed = generate_seed(install, session, args.base_seed.resolve(), args.seed_number)
    command = [str(install / "fleet-test.exe"), "--oot", "Ship", "--mm", "2Ship", "--seed", str(seed),
               "--session", str(session), "--slot", "0", "--smoke", "120", "--hidden", "1", "--song-walk", "1"]
    result = subprocess.run(command, cwd=install)
    print(f"log: {install / 'logs' / 'fleet-song-walk.jsonl'}", flush=True)
    return result.returncode


if __name__ == "__main__":
    sys.exit(main())
