"""Generates five headless seeds per item-pool case and checks what each one places, with every installed mod.

Covers OoT solo, MM solo and Fleet (shared, unshared, mixed). Give one --install per parallel worker, each a copy of the
real install. Known counts live in --work, outside the repository: they name local mods."""

import argparse
import json
import queue
import subprocess
import sys
import threading
from collections import Counter
from pathlib import Path

FLEET_ROOT = Path(__file__).resolve().parent.parent
SEEDS = (1001, 1002, 1003, 1004, 1005)
GENERATION_TIMEOUT = 600
GAMES = ("oot", "mm")
OOT = "gRandoSettings."
MM = "gRando.Options."
MM_MOD = "gRando.ModOptions."
INFINITE_MODES = range(3)
FORM_MODS = ("banjo_tooie_form.pool.banjo_kazooie", "mario_mask.")
# Their contents are rolled per seed, so only the number of bottles is fixed.
ROLLED_ITEMS = ("Bottle", "Bombchus", "Deku Nuts", "Deku Sticks")
CHAINS = {
    "oot-balanced-inf0": {
        "Kokiri Sword": (3, {"Kokiri Sword"}),
        "Master Sword": (2, {"Master Sword"}),
        "Hammer": (2, {"Megaton Hammer"}),
        "Hookshot": (3, {"Progressive Hookshot"}),
        "Biggoron Sword": (3, {"Progressive Goron Sword", "Biggoron's Sword"}),
        "Open Chests": (2, {"Open Chests"}),
        "Goron Lullaby": (2, {"mm.song.progressive_goron_lullaby"}),
    },
    "mm-normal-inf0-sling0": {
        "Kokiri Sword": (3, {"Progressive Sword", "nei.progressive.kokiri_sword"}),
        "Master Sword": (2, {"oot.equip.master_sword", "nei.progressive.master_sword"}),
        "Hammer": (2, {"oot.hammer", "nei.progressive.hammer"}),
        "Hookshot": (3, {"Hookshot", "nei.progressive.hookshot"}),
        "Biggoron Sword": (3, {"oot.equip.biggoron_sword", "nei.progressive.bgs", "Great Fairy's Sword"}),
        "Bombchu Bag": (3, {"nei.bag.bombchus", "nei.progressive.bombchus"}),
        "Deku Stick Bag": (3, {"nei.bag.deku_sticks", "nei.progressive.deku_sticks"}),
        "Deku Nut Bag": (3, {"nei.bag.deku_nuts", "nei.progressive.deku_nuts"}),
        "Open Chests": (2, {"nei.skill.open_chests"}),
    },
}
QUIET_OOT = {
    "EnemyRandomizer": 0, "EnemyRandomizerMinibosses": 0, "ShuffleBossEntrances": 0, "ShuffleDungeonsEntrances": 0,
    "ShuffleGanonTowerEntrance": 0, "DecoupleEntrances": 0, "ShuffleInteriorsEntrances": 0,
    "ShuffleGrottosEntrances": 0, "ShuffleOverworldEntrances": 0, "ShuffleOverworldSpawns": 0,
    "ShuffleThievesHideoutEntrances": 0, "ShuffleWarpSongs": 0, "ShuffleOwlDrops": 0, "MixedEntrances": 0,
    "SelectedStartingAge": 0, "StartingAge": 0, "ShuffleKeyRings": 0, "IceTrapPercent": 0, "BaseIceTraps": 0, "AdditionalIceTraps": 0,
    "Shopsanity": 1, "ShopsanityCount": 7, "MerchantPrices": 0, "ShopsanityPrices": 0, "ScrubsPrices": 0,
    "MQDungeons": 0, "GanonTrial": 0, "TriforceHuntTotalPieces": 0, "TriforcePieceCount": 0,
    "ShuffleGanonBossKey": 5, "ShuffleGanonsSoul": 3, "RainbowBridge": 4, "ShuffleWincon": 0, "ItemPool": 1,
    "InfiniteUpgrades": 0, "GossipStoneHints": 0, "BombchuBag": 2, "ShuffleOpenChest": 2, "ShuffleDekuStickBag": 1,
    "ShuffleDekuNutBag": 1,
}
QUIET_MM = {
    MM + "RO_ENEMY_RANDOMIZER": 0, MM + "RO_ENEMY_RANDOMIZER_MINIBOSSES": 0, MM + "RO_SHUFFLE_TRAPS": 0,
    MM + "RO_TRAP_AMOUNT": 0, MM + "RO_SHUFFLE_TRIFORCE_PIECES": 0, MM + "RO_TRIFORCE_PIECES_REQUIRED": 0,
    MM + "RO_ACCESS_MOON_TRIFORCE_COUNT": 0, MM + "RO_ACCESS_MOON_REMAINS_COUNT": 4,
    MM + "RO_SHUFFLE_MAJORA_SOUL": 0, MM + "RO_PLENTIFUL_ITEMS": 0, MM + "RO_HINTS_GOSSIP_STONES": 0,
    MM + "RO_HINTS_PURCHASEABLE": 0, MM_MOD + "mm_keyrings.mode": 0, MM_MOD + "unbound.bossShuffle": 0,
    MM_MOD + "unbound.dungeonShuffle": 0, MM_MOD + "oot.infinite_upgrades": 0,
    MM_MOD + "oot.slingshot.infinite_upgrades": 0, MM_MOD + "oot.bombchu_bag": 2, MM_MOD + "oot.shuffle_open_chest": 2,
    MM_MOD + "oot.shuffle_deku_stick_bag": 1, MM_MOD + "oot.shuffle_deku_nut_bag": 1,
}
POOL_VALUES = {"plentiful": 0, "balanced": 1, "scarce": 2}
MM_ITEM_POOLS = {"plentiful": 1, "balanced": 0, "scarce": 2}
MIXED_FAMILIES = "bows,wallets,ocarina,swords,health,hookshot,scale,grab,bottles"


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


def write_json(path, value):
    path.write_text(json.dumps(value, indent=1, sort_keys=True), encoding="utf-8")


def run_generator(install, arguments, log):
    command = [str(install / "fleet.exe"), "--internal-worker", "--oot", str(install / "Ship"), "--mm",
               str(install / "2Ship"), *map(str, arguments)]
    with open(log, "w", encoding="utf-8") as output:
        try:
            subprocess.run(command, stdout=output, stderr=subprocess.STDOUT, cwd=install, timeout=GENERATION_TIMEOUT)
        except subprocess.TimeoutExpired:
            output.write("timed out\n")


def probe_install(install, work):
    """The installed mods decide both the options and the item pairs, so they are read back from a first seed."""
    seed = work / "probe.json"
    pool = work / "probe.pool.json"
    for output, arguments in ((seed, ["--out", seed]), (pool, ["--shared", "all", "--pool", pool])):
        output.unlink(missing_ok=True)
        run_generator(install, ["--seed", "1", "--start", "oot", *arguments], output.with_suffix(".log"))
        if not output.exists():
            raise RuntimeError(f"the install cannot generate, see {output.with_suffix('.log')}")
    return read_json(seed), [pair["key"] for pair in read_json(pool)["pairs"]]


def build_settings(probe, oot=None, mm=None):
    blocks = {game: {"settings": dict(probe[game]["settings"])} for game in GAMES}
    blocks["oot"]["enabledTricks"] = []
    blocks["oot"]["settings"].update({OOT + key: value for key, value in {**QUIET_OOT, **(oot or {})}.items()})
    blocks["mm"]["settings"].update({**QUIET_MM, **(mm or {})})
    for block in blocks.values():
        settings = block["settings"]
        settings.update({key: 1 for key in settings if any(mod in key for mod in FORM_MODS)})
    blocks["goal"] = {"type": "bosses", "mode": "both", "pieces": 0}
    blocks["startingGame"] = "OOT"
    return blocks


def list_share_arguments(mode, pair_keys):
    if mode == "all":
        return ["--shared", "all"]
    if mode == "none":
        return ["--unshared", ",".join(pair_keys)]
    return ["--shared", MIXED_FAMILIES, "--unshared", ",".join(sorted(pair_keys)[::2])]


def list_cases(probe, pair_keys):
    cases = {}
    for pool, value in {**POOL_VALUES, "minimal": 3}.items():
        for infinite in INFINITE_MODES:
            settings = build_settings(probe, oot={"ItemPool": value, "InfiniteUpgrades": infinite})
            cases[f"oot-{pool}-inf{infinite}"] = (settings, ["--solo", "oot"])
    for pool, plentiful in (("normal", 0), ("plentiful", 1), ("scarce", 2)):
        for infinite in range(2):
            for sling in INFINITE_MODES:
                options = {MM + "RO_PLENTIFUL_ITEMS": plentiful, MM_MOD + "oot.infinite_upgrades": infinite,
                           MM_MOD + "oot.slingshot.infinite_upgrades": sling}
                cases[f"mm-{pool}-inf{infinite}-sling{sling}"] = (build_settings(probe, mm=options), ["--solo", "mm"])
    for pool, value in POOL_VALUES.items():
        settings = build_settings(probe, {"ItemPool": value}, {MM + "RO_PLENTIFUL_ITEMS": MM_ITEM_POOLS[pool]})
        for mode in ("none", "all", "mixed"):
            cases[f"fleet-{pool}-{mode}"] = (settings, list_share_arguments(mode, pair_keys))
    return cases


def count_placed(fill):
    foreign = {(entry["checkGame"], entry["checkName"]): (entry["itemGame"], entry["itemName"])
               for entry in fill.get("foreign", [])}
    return Counter(foreign.get((game, check), (game, item))
                   for game in GAMES for check, item in fill.get(game, {}).items())


def count_pooled(dumps):
    counts = Counter()
    for game, dump in dumps.items():
        counts.update((game, entry["name"]) for entry in dump["pool"])
        counts.update((game, entry["item"]) for entry in dump["fixed"])
    return counts


def drop_filler(counts, junk):
    return {item: copies for item, copies in counts.items()
            if item not in junk and not any(rolled in item[1] for rolled in ROLLED_ITEMS)}


def read_seed(folder, seed):
    dumps = {game: read_json(folder / f"{seed}.dumps" / f"{game}.json") for game in GAMES}
    placed = count_placed(read_json(folder / f"{seed}.dumps" / "fill.json"))
    junk = {(game, entry["name"]) for game, dump in dumps.items() for entry in dump["pool"]
            if entry["category"] == "junk" and not entry["advancement"]}
    bottles = sum(copies for (_, name), copies in placed.items() if "Bottle" in name)
    return drop_filler(placed, junk), drop_filler(count_pooled(dumps), junk), bottles


def format_item(item):
    return f"{item[0]}:{item[1]}"


def list_changes(before, after):
    return [f"{format_item(item)} {before.get(item, 0)}>{after.get(item, 0)}"
            for item in sorted(set(before) | set(after)) if before.get(item, 0) != after.get(item, 0)]


def check_case(name, folder, failures):
    """Returns the copies the first seed placed, once every seed was held against it."""
    generated = [seed for seed in SEEDS if (folder / f"{seed}.json").exists()]
    failures += [f"{name}: seed {seed} did not generate, see {folder / f'{seed}.log'}"
                 for seed in SEEDS if seed not in generated]
    if not generated:
        return None
    placed, pooled, bottles = read_seed(folder, generated[0])
    for seed in generated[1:]:
        other, _, other_bottles = read_seed(folder, seed)
        changes = list_changes(placed, other)
        if changes or other_bottles != bottles:
            failures.append(f"{name}: seed {seed} differs: {', '.join(changes)} (bottles {bottles}>{other_bottles})")
    is_shared = name.endswith(("-all", "-mixed"))
    if not is_shared:
        failures += [f"{name}: pooled>placed {change}" for change in list_changes(pooled, placed)]
    return placed


def check_chains(counts, failures):
    for case, chains in CHAINS.items():
        if counts.get(case) is None:
            continue
        game = case.split("-")[0]
        for chain, (levels, members) in chains.items():
            copies = sum(counts[case].get((game, member), 0) for member in members)
            if copies != levels:
                failures.append(f"{case}: the {chain} chain has {copies} copies for {levels} levels")


def check_known(counts, known_path, should_update, failures):
    flat = {case: {format_item(item): copies for item, copies in placed.items()}
            for case, placed in counts.items() if placed is not None}
    known = read_json(known_path) if known_path.exists() else {}
    if should_update:
        write_json(known_path, {**known, **flat})
        print(f"stored the known counts in {known_path}")
        return
    for case in sorted(set(flat) & set(known)):
        before, after = known[case], flat[case]
        failures += [f"{case}: known {item} {before.get(item, 0)}>{after.get(item, 0)}"
                     for item in sorted(set(before) | set(after)) if before.get(item, 0) != after.get(item, 0)]


def generate(install, folder, seed, arguments):
    output = folder / f"{seed}.json"
    output.unlink(missing_ok=True)
    run_generator(install, ["--settings", folder / "settings.json", "--seed", seed, "--out", output, "--dumps",
                            folder / f"{seed}.dumps", *arguments], folder / f"{seed}.log")


def generate_cases(installs, cases, work):
    jobs = queue.Queue()
    for name, (settings, arguments) in cases.items():
        folder = work / "cases" / name
        folder.mkdir(parents=True, exist_ok=True)
        write_json(folder / "settings.json", settings)
        for seed in SEEDS:
            jobs.put((folder, seed, arguments))

    def drain(install):
        while True:
            try:
                folder, seed, arguments = jobs.get_nowait()
            except queue.Empty:
                return
            generate(install, folder, seed, arguments)
            print(folder.name, seed, flush=True)

    workers = [threading.Thread(target=drain, args=(install,)) for install in installs]
    for worker in workers:
        worker.start()
    for worker in workers:
        worker.join()


def parse_arguments():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--install", type=Path, action="append", required=True)
    parser.add_argument("--work", type=Path, default=FLEET_ROOT / "build" / "pool-regression")
    parser.add_argument("--case", action="append", default=[], help="only cases whose name starts with this")
    parser.add_argument("--update-known", action="store_true")
    args = parser.parse_args()
    args.install = [install.resolve() for install in args.install]
    for install in args.install:
        if any((install / game).resolve() != install / game for game in ("Ship", "2Ship")):
            parser.error(f"{install} links to the real games; copy them first")
    return args


def main():
    args = parse_arguments()
    work = args.work.resolve()
    work.mkdir(parents=True, exist_ok=True)
    probe, pair_keys = probe_install(args.install[0], work)
    cases = {name: case for name, case in list_cases(probe, pair_keys).items()
             if not args.case or name.startswith(tuple(args.case))}
    generate_cases(args.install, cases, work)

    failures = []
    counts = {name: check_case(name, work / "cases" / name, failures) for name in cases}
    check_chains(counts, failures)
    check_known(counts, work / "known_counts.json", args.update_known, failures)
    (work / "report.txt").write_text("\n".join(failures) + "\n", encoding="utf-8")
    print(f"{len(cases)} cases, {len(failures)} failures: {work / 'report.txt'}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
