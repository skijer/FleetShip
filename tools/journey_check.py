"""Plays real Fleet seeds the way players do and judges every run by item name.

Each scenario generates a seed with the real worker, then drives fleet-test --journey-walk: gifts and checks of the
seed in one game, a portal crossing, the same in the other game, and back again. The walk records what both games own
after every step; this tool decides whether anything was lost, doubled or shared against the seed's choices, and
whether a save survives what happens to players: closing Fleet, a crash, a game update, a copied or erased slot, a
second window, a moved saves folder and a folder with accents in its name.

Fleet runs from a private copy of the install (--copy), so the saves and settings of the real one are never touched.
The walk needs the test mod that answers the inventory snapshot in both games.
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

import share_check

REPOSITORY = Path(__file__).resolve().parent.parent
PLAY_TIMEOUT = 900
HOLD_MARKER = "journey walk holding"
SECOND_WINDOW_MESSAGE = "This file is open in another Fleet window."
SEED_ERRORS = ("does not belong to this Fleet seed", "belongs to a different seed", "could not read its save",
               "save for this file is missing")
GAMES = ("oot", "mm")
RUN = "1"
INSTALL_FILES = ("fleet.exe", "fleet-test.exe", "libultraship.dll", "fleetship.json", "imgui.ini")
GAME_SKIPPED = (".pdb", ".lib", ".exp", ".log")
GAME_SKIPPED_FOLDERS = ("Save", "saves", "logs")


def other(game):
    return "mm" if game == "oot" else "oot"


def copy_install(source, target):
    """A playable copy without saves, logs or build leftovers: the games' folders may be links in the source."""
    target.mkdir(parents=True, exist_ok=True)
    for name in INSTALL_FILES:
        if (source / name).exists():
            shutil.copy2(source / name, target / name)
    shutil.copytree(source / "mods", target / "mods", dirs_exist_ok=True)
    for game in ("Ship", "2Ship"):
        for entry in (source / game).iterdir():
            is_leftover = entry.suffix in GAME_SKIPPED or ".locked-" in entry.name
            if entry.is_dir() and entry.name not in GAME_SKIPPED_FOLDERS:
                shutil.copytree(entry, target / game / entry.name, dirs_exist_ok=True)
            elif entry.is_file() and not is_leftover:
                (target / game).mkdir(exist_ok=True)
                shutil.copy2(entry, target / game / entry.name)


class Bench:
    """One install, one output folder and the seeds generated for it."""

    def __init__(self, install, output, settings, baseline, seed_number):
        self.install = install
        self.output = output
        self.settings = settings
        self.baseline = baseline
        self.seed_number = seed_number
        self.pool_keys = None
        self.results = []

    def write_settings(self, name, changes):
        settings = json.loads(self.settings.read_text(encoding="utf-8"))
        for game, values in changes.items():
            settings[game]["settings"].update(values)
        path = self.output / f"{name}.settings.json"
        path.write_text(json.dumps(settings), encoding="utf-8")
        return path

    def share_arguments(self, mode, settings):
        if self.pool_keys is None:
            self.pool_keys = share_check.request_pool_pairs(self.install, settings, self.seed_number, self.output)
        choices = share_check.list_choices(self.install, self.baseline, self.output, self.pool_keys)
        return share_check.share_arguments(self.install, choices[mode], self.baseline, self.output)

    def generate(self, name, share, start, cross, settings_changes):
        """The seed a player gets from these launcher choices, generated once per output folder."""
        seed_file = self.output / f"{name}.seed.json"
        if seed_file.exists():
            return seed_file
        settings = self.write_settings(name, settings_changes)
        arguments = ["--settings", str(settings), "--seed", str(self.seed_number), "--start", start]
        arguments += self.share_arguments(share, settings)
        if cross:
            arguments += ["--cross", cross]
        command = share_check.worker(self.install, *arguments, "--out", str(seed_file))
        status = share_check.run(command, seed_file.with_suffix(".log"), share_check.GENERATION_TIMEOUT)
        if status != 0 or not seed_file.exists():
            raise RuntimeError(f"no seed for {name}, see {seed_file.with_suffix('.log')}")
        return seed_file

    def record(self, scenario, options, problems, evidence):
        verdict = "FAIL" if problems else "PASS"
        self.results.append({"scenario": scenario, "options": options, "result": verdict, "problems": problems,
                             "evidence": evidence})
        print(f"{verdict}  {scenario}  [{options}]", flush=True)
        for line in problems:
            print(f"      FAIL {line}", flush=True)
        for line in evidence:
            print(f"      {line}", flush=True)


class Play:
    """One Fleet process driven by a journey script."""

    def __init__(self, bench, name, steps, arguments):
        self.bench = bench
        self.name = name
        self.log = bench.output / f"{name}.log"
        self.records_file = bench.output / f"{name}.jsonl"
        script = bench.output / f"{name}.script.json"
        script.write_text(json.dumps({"steps": steps}), encoding="utf-8")
        install = bench.install
        self.command = [str(install / "fleet-test.exe"), "--oot", str(install / "Ship"), "--mm",
                        str(install / "2Ship"), "--smoke", "120", "--hidden", "1", "--journey-walk", str(script),
                        "--share-walk-baseline", str(bench.baseline), *arguments]
        self.status = None
        self.records = []
        # A second window beside a running one must leave that one's walk log alone.
        self.shares_install = False

    def start(self):
        walk_log = self.bench.install / "logs" / "fleet-journey-walk.jsonl"
        if walk_log.exists() and not self.shares_install:
            walk_log.unlink()
        self.output = open(self.log, "w", encoding="utf-8")
        self.process = subprocess.Popen(self.command, stdout=self.output, stderr=subprocess.STDOUT,
                                        cwd=self.bench.install)
        return self

    def text(self):
        return self.log.read_text(encoding="utf-8", errors="replace")

    def wait_for(self, marker, timeout=PLAY_TIMEOUT):
        deadline = time.time() + timeout
        while time.time() < deadline:
            if marker in self.text():
                return True
            if self.process.poll() is not None:
                return marker in self.text()
            time.sleep(0.2)
        return False

    def finish(self, timeout=PLAY_TIMEOUT):
        try:
            self.status = self.process.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            self.kill()
            self.status = "timeout"
        self.collect()
        return self

    def kill(self):
        """Ends the process as a crash or a power cut would: nothing gets to flush or commit."""
        subprocess.run(["taskkill", "/F", "/PID", str(self.process.pid)], capture_output=True, check=False)
        self.process.wait(timeout=60)
        self.status = "killed"
        self.collect()
        return self

    def collect(self):
        self.output.close()
        walk_log = self.bench.install / "logs" / "fleet-journey-walk.jsonl"
        if walk_log.exists() and not self.shares_install:
            shutil.copy(walk_log, self.records_file)
            lines = self.records_file.read_text(encoding="utf-8").splitlines()
            self.records = [json.loads(line) for line in lines if line.startswith("{") and '"step"' in line]

    def run(self, timeout=PLAY_TIMEOUT):
        return self.start().finish(timeout)

    def errors(self):
        lines = [line for line in self.text().splitlines()
                 if any(error in line for error in SEED_ERRORS) or "stopped:" in line or "crash:" in line]
        if self.status != 0:
            lines.append(f"{self.name} ended with {self.status}, see {self.log}")
        for record in self.records:
            lines += [f"{self.name} step {record['step']}: {problem}" for problem in record.get("problems", [])]
        return lines


def menu_arguments(saves, slot):
    """Opens a slot the way a player does: Fleet's file select reads slots.json and loads the file."""
    return ["--saves", str(saves), "--smoke-new", str(slot), "--smoke-resume", "1"]


def slot_folder(saves, slot=0):
    return saves / f"slot{slot}" / RUN / "session" / f"slot{slot}"


def write_slots(saves, slot=0):
    run = saves / f"slot{slot}" / RUN
    slots = {str(slot): {"seed": str(run / "seed.json"), "session": str(run / "session"), "number": RUN}}
    (saves / "slots.json").write_text(json.dumps(slots), encoding="utf-8")


def is_loaded(record, game):
    """A game still at its file select has no save in memory: what it answers about items means nothing."""
    return record[game]["scene"] >= 0


def owned_names(record, game):
    if not is_loaded(record, game):
        return set()
    return {name for name, owned in record[game]["owned"].items() if owned}


def tier_of(record, game, tier):
    """A game that is not playing yet reports no tiers at all."""
    return (record[game]["tiers"] or {}).get(tier, 0)


def gift_id_suffix(source, item):
    return f"give:{source}:", f":{item}"


def find_gift(deliveries, source, item):
    prefix, suffix = gift_id_suffix(source, item)
    for delivery in deliveries:
        if delivery["id"].startswith(prefix) and delivery["id"].endswith(suffix):
            return delivery["id"]
    return None


def first_arrival(records, start, game):
    """The first record at or after `start` taken with `game` running, when its deliveries have landed."""
    for record in records[start:]:
        if record["active"] == game:
            return record
    return None


def judge_gifts(records):
    """Each gift against the seed: a shared one reaches the other game once, an unshared one stays home."""
    problems, unconfirmed = [], []
    for index, record in enumerate(records):
        if record["do"] != "give":
            continue
        before = records[index - 1] if index > 0 else record
        for gift in record.get("gifts", []):
            problems += judge_gift(records, index, before, gift, unconfirmed)
    return problems, unconfirmed


def judge_gift(records, index, before, gift, unconfirmed):
    record = records[index]
    source = record["source"]
    target = other(source)
    arrival = first_arrival(records, index, target)
    if arrival is None or not gift["twin"]:
        return []
    name = f"{source}:{gift['item']} -> {target}:{gift['twin']}"
    if gift["tier"]:
        rose = tier_of(arrival, target, gift["tier"]) > tier_of(before, target, gift["tier"])
        if gift["shared"] and not rose:
            return [f"{name}: shared tier {gift['tier']} did not rise"]
        if not gift["shared"] and rose and not record.get("sharedTiers", {}).get(gift["tier"]):
            return [f"{name}: unshared tier {gift['tier']} rose"]
        return []
    delivery = find_gift(arrival[target]["deliveries"], source, gift["item"])
    if gift["shared"] and delivery is None:
        return [f"{name}: shared but nothing was sent"]
    if gift["shared"] and delivery not in arrival[target]["received"]:
        return [f"{name}: sent but never received"]
    if not gift["shared"] and delivery is not None:
        return [f"{name}: unshared but it was sent"]
    if gift["shared"] and not arrival[target]["owned"].get(gift["twin"], False):
        unconfirmed.append(gift["twin"])
    return []


def list_collected(records):
    """Per game, every item the journey put there: its gifts, the twins of the shared ones and the checks' items."""
    collected = {game: set() for game in GAMES}
    for record in records:
        for gift in record.get("gifts", []):
            collected[record["source"]].add(gift["item"])
            if gift["shared"] and gift["twin"]:
                collected[other(record["source"])].add(gift["twin"])
        for check in record.get("checks", []):
            collected[check["itemGame"]].add(check["item"])
    return collected


def judge_no_losses(records, label=""):
    """An item the journey collected never stops being owned; ammo and refills answer by capacity and may."""
    problems = []
    collected = list_collected(records)
    for previous, record in zip(records, records[1:]):
        for game in GAMES:
            lost = sorted((owned_names(previous, game) - owned_names(record, game)) & collected[game])
            if lost:
                problems.append(f"{label}{game} lost {', '.join(lost)} at step {record['step']} ({record['do']})")
    return problems


def judge_no_doubles(records):
    """A delivery reaches a game once, and a crossing with nothing new given leaves the inventory as it was."""
    problems = []
    last_snapshot = {}
    for record in records:
        for game in GAMES:
            for field in ("deliveries", "received"):
                ids = [entry["id"] if isinstance(entry, dict) else entry for entry in record[game][field]]
                repeated = sorted({entry for entry in ids if ids.count(entry) > 1})
                if repeated:
                    problems.append(f"{game} {field} repeat {', '.join(repeated)} at step {record['step']}")
        if record["do"] in ("give", "collect"):
            last_snapshot = {}
        active = record["active"]
        snapshot = record.get("snapshot")
        if active in last_snapshot and snapshot != last_snapshot[active]:
            changes = share_check_changes(last_snapshot[active], snapshot)
            problems.append(f"{active} inventory changed on a crossing with nothing given, step {record['step']}: "
                            f"{'; '.join(changes)}")
        if snapshot and record["do"] == "travel":
            last_snapshot[active] = snapshot
    return problems


def share_check_changes(before, after, path=""):
    if isinstance(before, dict) and isinstance(after, dict):
        changes = []
        for key in sorted(set(before) | set(after)):
            changes += share_check_changes(before.get(key), after.get(key), f"{path}.{key}")
        return changes
    return [] if before == after else [f"{path}: {json.dumps(before)} -> {json.dumps(after)}"]


def judge_same_state(before, after, label):
    """What a reopened save must give back: the same items, tiers, receipts and item record in both games."""
    problems = []
    if sorted(map(tuple, before["record"])) != sorted(map(tuple, after["record"])):
        problems.append(f"{label}: the item record changed ({len(before['record'])} -> {len(after['record'])})")
    for game in GAMES:
        if not is_loaded(before, game) or not is_loaded(after, game):
            problems.append(f"{label}: {game} was not loaded, so its items could not be compared")
            continue
        lost = sorted(owned_names(before, game) - owned_names(after, game))
        gained = sorted(owned_names(after, game) - owned_names(before, game))
        if lost:
            problems.append(f"{label}: {game} lost {', '.join(lost)}")
        if gained:
            problems.append(f"{label}: {game} gained {', '.join(gained)}")
        if before[game]["tiers"] != after[game]["tiers"]:
            problems.append(f"{label}: {game} shared tiers changed")
        if sorted(before[game]["received"]) != sorted(after[game]["received"]):
            problems.append(f"{label}: {game} receipts changed")
    if before["active"] == after["active"] and before.get("snapshot") and after.get("snapshot"):
        changes = share_check_changes(before["snapshot"], after["snapshot"])
        if changes:
            problems.append(f"{label}: {before['active']} inventory changed: {'; '.join(changes)}")
    return problems


def find_labelled(records, label):
    return next((record for record in records if record.get("label") == label), None)


def mark_gift_sources(records):
    for record in records:
        if record["do"] == "give":
            record["source"] = record["giftGame"]
    return records


def round_trip_steps(start, trips, checks):
    """Gifts, checks and a save in one game, a portal crossing, the same there, and back; then quiet crossings."""
    steps = [*VISIT_BOTH, {"do": "travel", "to": start, "via": "switch"}, {"do": "observe", "label": "start"}]
    game = start
    for trip in range(trips):
        skip = (trip // 2) * 4
        steps.append({"do": "give", "game": game, "pick": {"shared": 4, "unshared": 3, "skip": skip}})
        if checks:
            steps.append({"do": "collect", "game": game, "count": 2, "skip": (trip // 2) * 2})
        steps.append({"do": "save"})
        game = other(game)
        steps.append({"do": "travel", "to": game, "via": "portal"})
    for _ in range(4):
        game = other(game)
        steps.append({"do": "travel", "to": game, "via": "portal", "label": "quiet"})
    steps.append({"do": "save", "label": "end"})
    return steps


def annotate(steps, records):
    """Copies each give step's game onto its record: the walk logs where Link stood, not whose items were given."""
    for record in records:
        step = steps[record["step"] - 1]
        if record["do"] == "give":
            record["giftGame"] = step["game"]
    return mark_gift_sources(records)


def describe(records):
    gifts = sum(len(record.get("gifts", [])) for record in records)
    shared = sum(gift["shared"] for record in records for gift in record.get("gifts", []))
    checks = [check for record in records for check in record.get("checks", [])]
    crossings = sum(record["do"] == "travel" and record["from"] != record["active"] for record in records)
    saves = sum(record["do"] == "save" for record in records)
    end = records[-1] if records else None
    lines = [f"{crossings} crossings, {gifts} gifts ({shared} shared), {len(checks)} checks collected, "
             f"{saves} player saves"]
    if end:
        lines.append(f"at the end OoT owns {len(owned_names(end, 'oot'))} items and MM {len(owned_names(end, 'mm'))};"
                     f" the item record holds {len(end['record'])} checks")
    for check in checks:
        lines.append(f"check {check['check']} -> {check['itemGame']}:{check['item']}")
    return lines


def judge_checks(records):
    problems = []
    for index, record in enumerate(records):
        for check in record.get("checks", []):
            arrival = first_arrival(records, index, check["itemGame"])
            delivery = f"{record['active']}:{check['check']}"
            if not check["collected"]:
                problems.append(f"check {check['check']} was refused")
            elif arrival and delivery not in arrival[check["itemGame"]]["received"]:
                problems.append(f"{check['itemGame']} never received {check['item']} from {delivery}")
    return problems


def judge_journey(steps, play):
    records = annotate(steps, play.records)
    problems = play.errors()
    gift_problems, unconfirmed = judge_gifts(records)
    problems += gift_problems + judge_checks(records) + judge_no_losses(records) + judge_no_doubles(records)
    evidence = describe(records)
    if unconfirmed:
        evidence.append(f"received, owning not readable by name: {', '.join(sorted(set(unconfirmed)))}")
    return problems, evidence


def list_files(folder):
    return sorted(str(path.relative_to(folder)).replace(os.sep, "/") for path in folder.rglob("*") if path.is_file())


def find_rejected(folder):
    """Saves a game set aside instead of loading: the mark of a save an update threw away."""
    return [name for name in list_files(folder)
            if "_invalid_" in name or name.endswith(".bak") or name.startswith("rejected/")]


# A session opens in one game only: a plain switch there and back loads the other one's save too.
VISIT_BOTH = [{"do": "travel", "via": "switch"}, {"do": "travel", "via": "switch"}]
OBSERVE = [*VISIT_BOTH, {"do": "observe", "label": "reopened"}]


class Scenarios:
    def __init__(self, bench):
        self.bench = bench

    def play(self, name, steps, arguments):
        play = Play(self.bench, name, steps, arguments).run()
        annotate(steps, play.records)
        return play

    def seed(self, share="mixed", start="oot", cross="", wallet=0):
        """One seed per set of launcher choices, shared by every scenario that plays those choices."""
        changes = {"oot": {"gRandoSettings.ShuffleChildWallet": wallet},
                   "mm": {"gRando.ModOptions.oot.shuffle_child_wallet": wallet}}
        name = f"seed-{share}-{start}-{cross.replace(',', '+') or 'plain'}"
        return self.bench.generate(name, share, start, cross, changes)

    def new_saves(self, name, seed_file):
        """A saves folder as the file select leaves it after New File: slots.json naming one run and its seed."""
        saves = self.bench.output / "saves" / f"{name}-{int(time.time())}"
        run = saves / "slot0" / RUN
        (run / "session").mkdir(parents=True)
        shutil.copy(seed_file, run / "seed.json")
        write_slots(saves)
        return saves

    def copy_saves(self, name, saves):
        copy = self.bench.output / "saves" / f"{name}-{int(time.time())}"
        shutil.copytree(saves, copy, ignore=shutil.ignore_patterns("*.lock"))
        write_slots(copy)
        return copy

    def played_saves(self, name, seed_file, start="oot", trips=2):
        """A slot with progress and saves in both games, closed normally, and the play that made it."""
        saves = self.new_saves(name, seed_file)
        steps = round_trip_steps(start, trips, checks=True)
        return saves, steps, self.play(f"{name}.play", steps, menu_arguments(saves, 0))

    def round_trip(self, share, start, cross):
        name = f"roundtrip-{share}-{start}-{'cross' if cross else 'plain'}"
        seed_file = self.seed(share, start, cross)
        steps = round_trip_steps(start, trips=4, checks=True)
        play = self.play(name, steps, menu_arguments(self.new_saves(name, seed_file), 0))
        problems, evidence = judge_journey(steps, play)
        options = f"shared={share}, start={start}, cross={cross or 'off'}, child wallet shuffle off"
        self.bench.record("A sharing round trip", options, problems, evidence)

    def reopen(self, name, saves, before, label, slot=0, extra=()):
        play = self.play(name, OBSERVE, [*menu_arguments(saves, slot), *extra])
        problems = play.errors()
        if play.records:
            problems += judge_same_state(before, play.records[0], label)
        else:
            problems.append(f"{label}: the reopened slot recorded nothing, see {play.log}")
        return problems, play

    def save_and_reopen(self):
        seed_file = self.seed("mixed", "oot", "dungeons,bosses")
        saves, steps, play = self.played_saves("b1", seed_file)
        problems, evidence = judge_journey(steps, play)
        if play.records:
            more, reopened = self.reopen("b1.reopen", saves, play.records[-1], "after reopening")
            problems += more
            evidence.append(f"reopened: exit {reopened.status}, {len(reopened.records)} records")
        slot = slot_folder(saves)
        evidence.append(f"slot files: {', '.join(name for name in list_files(slot) if 'committed' not in name)}")
        problems += [f"set aside: {name}" for name in find_rejected(slot)]
        self.bench.record("B1 save in both games, close, reopen", "mixed, start oot, cross", problems, evidence)
        return seed_file, saves, play

    def close_without_saving(self):
        """A save in the start game, then more play and a crossing the player never saves before closing Fleet."""
        for start in GAMES:
            saves = self.new_saves(f"b2-{start}", self.seed("all", start, ""))
            steps = [*VISIT_BOTH, {"do": "travel", "to": start, "via": "switch"},
                     {"do": "give", "game": start, "pick": {"shared": 3, "unshared": 2}},
                     {"do": "save", "label": "saved"},
                     {"do": "give", "game": start, "pick": {"shared": 3, "unshared": 2, "skip": 3}},
                     {"do": "travel", "to": other(start), "via": "portal"},
                     {"do": "give", "game": other(start), "pick": {"shared": 2, "unshared": 2, "skip": 6}}]
            play = self.play(f"b2-{start}.play", steps, menu_arguments(saves, 0))
            problems = play.errors()
            evidence = []
            saved = find_labelled(play.records, "saved")
            if saved:
                more, reopened = self.reopen(f"b2-{start}.reopen", saves, saved, "reopened")
                problems += more
                evidence.append(f"reopened with exit {reopened.status} at the state saved in {start}: "
                                f"{len(saved['record'])} checks in the item record, no seed-mismatch message")
            else:
                problems.append(f"the save step recorded nothing, see {play.log}")
            self.bench.record("B2 save in one game, cross, close", f"all shared, start {start}", problems, evidence)

    def crash(self):
        """taskkill /F at several moments; the slot must come back at a state the player saved, whole."""
        seed_file = self.seed("mixed", "oot", "dungeons,bosses")
        unsaved = {"do": "give", "game": "mm", "pick": {"shared": 6, "unshared": 4, "skip": 5}}
        cases = {"idle after unsaved play": [unsaved, {"do": "wait", "frames": 200}],
                 "mid-gifts": [{**unsaved, "settle": False}],
                 "mid-crossing": [unsaved, {"do": "travel", "to": "oot", "via": "portal", "settle": False}],
                 "mid-save": [unsaved, {"do": "save", "settle": False}]}
        for case, last_steps in cases.items():
            name = f"b3-{case.replace(' ', '-')}"
            saves = self.new_saves(name, seed_file)
            steps = [*VISIT_BOTH, {"do": "travel", "to": "oot", "via": "switch"},
                     {"do": "give", "game": "oot", "pick": {"shared": 4, "unshared": 3}},
                     {"do": "save"}, {"do": "travel", "to": "mm", "via": "portal"},
                     {"do": "give", "game": "mm", "pick": {"shared": 4, "unshared": 3}},
                     {"do": "save", "label": "saved"}, *last_steps, {"do": "hold"}]
            play = Play(self.bench, f"{name}.play", steps, menu_arguments(saves, 0)).start()
            held = play.wait_for(HOLD_MARKER)
            play.kill()
            annotate(steps, play.records)
            problems = [] if held else [f"the run never reached its hold, see {play.log}"]
            reopened = self.play(f"{name}.reopen", OBSERVE, menu_arguments(saves, 0))
            problems += reopened.errors()
            evidence = [f"killed with taskkill /F while {case}; reopened with exit {reopened.status}"]
            saved = find_labelled(play.records, "saved")
            if saved and reopened.records:
                accepted = {"the last save": saved}
                if case == "mid-save":
                    accepted["the save in flight"] = play.records[-1]
                verdicts = {label: judge_same_state(state, reopened.records[0], label)
                            for label, state in accepted.items()}
                matched = [label for label, found in verdicts.items() if not found]
                problems += [] if matched else verdicts["the last save"]
                evidence.append(f"came back at {matched[0] if matched else 'no saved state'}: OoT owns "
                                f"{len(owned_names(reopened.records[0], 'oot'))}, MM "
                                f"{len(owned_names(reopened.records[0], 'mm'))}")
            else:
                problems.append("no state to compare")
            self.bench.record("B3 process killed", f"mixed, cross, {case}", problems, evidence)

    def cycle(self):
        """The Song of Time's save, then the moon: what OoT sent since that save must be granted again, once."""
        saves = self.new_saves("b10", self.seed("all", "mm", ""))
        steps = [*VISIT_BOTH, {"do": "travel", "to": "mm", "via": "switch"},
                 {"do": "give", "game": "mm", "pick": {"shared": 3, "unshared": 2}},
                 {"do": "save", "mode": "cycle", "label": "cycle"},
                 {"do": "travel", "to": "oot", "via": "portal"},
                 {"do": "give", "game": "oot", "pick": {"shared": 5, "unshared": 2, "skip": 3}},
                 {"do": "travel", "to": "mm", "via": "portal", "label": "received"},
                 {"do": "save", "mode": "moonCrash"}, {"do": "wait", "frames": 300, "label": "granted again"}]
        play = self.play("b10.moon", steps, menu_arguments(saves, 0))
        problems = play.errors()
        evidence = []
        received = find_labelled(play.records, "received")
        again = find_labelled(play.records, "granted again")
        if received and again:
            problems += judge_same_state(received, again, "after the moon crash")
            sent = [entry for entry in received["mm"]["received"] if entry.startswith("give:oot:")]
            evidence.append(f"MM held {len(sent)} items from OoT since its cycle save; after the moon crash it owns "
                            f"{len(owned_names(again, 'mm'))} items (before: {len(owned_names(received, 'mm'))})")
        else:
            problems.append(f"the moon crash steps recorded nothing, see {play.log}")
        cycle = find_labelled(play.records, "cycle")
        if cycle:
            more, reopened = self.reopen("b10.reopen", saves, cycle, "reopened after the cycle save")
            problems += more
            evidence.append(f"reopened with exit {reopened.status} at the Song of Time save")
        self.bench.record("B10 MM cycle save, moon crash, reopen", "all shared, start mm", problems, evidence)

    def game_update(self, saves, played):
        """The same slot as an older build wrote it: the version each game stamps into its save goes back."""
        copy = self.copy_saves("b4", saves)
        slot = slot_folder(copy)
        stamped = []
        for folder in (slot, slot / "committed"):
            stamped += age_oot_save(folder / "oot" / "Save" / "file1.sav")
            stamped += age_mm_save(folder / "mm" / "saves" / "file1.json")
        problems, reopened = self.reopen("b4.reopen", copy, played.records[-1], "old-build save")
        problems += [f"set aside: {name}" for name in find_rejected(slot)]
        if not stamped:
            problems.append("no version field was found to age")
        evidence = [f"aged {', '.join(sorted(set(stamped)))}", f"reopened with exit {reopened.status}",
                    f"files set aside: {find_rejected(slot) or 'none'}"]
        self.bench.record("B4 save from an older game build", "mixed, cross", problems, evidence)

    def slot_copy(self, saves, played):
        root = self.copy_saves("b5", saves)
        before = played.records[-1]
        problems, play = self.reopen("b5.copy", root, before, "the copy", 1, ["--test-manage", "copy:0:1"])
        more, original = self.reopen("b5.original", root, before, "the original")
        slots = json.loads((root / "slots.json").read_text(encoding="utf-8"))
        evidence = [line for line in play.text().splitlines() if "manage test" in line]
        evidence += [f"slots after the copy: {sorted(slots)}", f"copy opened with exit {play.status}",
                     f"original opened with exit {original.status}"]
        self.bench.record("B5 slot copy", "mixed, cross", problems + more, evidence)
        return root

    def erase_and_recreate(self, root, played):
        """Erases slot 1 in the file select, then generates a new file there the way New File does."""
        arguments = ["--saves", str(root), "--test-manage", "erase:1:0", "--smoke-new", "1", "--smoke-resume", "0"]
        fresh_play = Play(self.bench, "b6.new", OBSERVE, arguments).run(1800)
        problems = fresh_play.errors()
        evidence = [line for line in fresh_play.text().splitlines() if "manage test" in line]
        if fresh_play.records:
            fresh = fresh_play.records[0]
            gifts = [entry for entry in fresh["record"] if entry[0] not in GAMES]
            for game in GAMES:
                stale = [entry for entry in fresh[game]["received"] if entry.startswith("give:")]
                problems += [f"the new file's {game} holds the erased file's receipt {entry}" for entry in stale]
            problems += [f"the new file's item record holds {entry}" for entry in gifts]
            evidence.append(f"new file: {len(fresh['record'])} starting checks in its item record, OoT owns "
                            f"{len(owned_names(fresh, 'oot'))} items and MM {len(owned_names(fresh, 'mm'))} (the "
                            f"erased file: {len(owned_names(played.records[-1], 'oot'))} and "
                            f"{len(owned_names(played.records[-1], 'mm'))})")
        else:
            problems.append(f"the new file recorded nothing, see {fresh_play.log}")
        self.bench.record("B6 erase a slot, new file on its number", "launcher defaults", problems, evidence)

    def second_window(self, saves, played):
        copy = self.copy_saves("b7", saves)
        first = Play(self.bench, "b7.first", [{"do": "hold"}], menu_arguments(copy, 0)).start()
        held = first.wait_for(HOLD_MARKER)
        second = Play(self.bench, "b7.second", OBSERVE, menu_arguments(copy, 0))
        second.shares_install = True
        refused = second.start().wait_for(SECOND_WINDOW_MESSAGE, 300)
        second.kill()
        first.kill()
        problems = [] if held else [f"the first window never opened the slot, see {first.log}"]
        if not refused or "journey walk:" in second.text():
            problems.append("the second window was not refused with the message")
        after, reopened = self.reopen("b7.after", copy, played.records[-1], "after both windows")
        evidence = [line for line in second.text().splitlines() if SECOND_WINDOW_MESSAGE in line][:1]
        evidence.append(f"the slot reopened with exit {reopened.status} once both windows were gone")
        self.bench.record("B7 second window on the same slot", "mixed, cross", problems + after, evidence)

    def moved_saves(self, saves, played, folder_name, scenario):
        """The saves folder moves away whole, so every path its slots.json holds is gone."""
        origin = self.copy_saves("origin", saves)
        moved = self.bench.output / "saves" / f"{folder_name}-{int(time.time())}"
        shutil.move(origin, moved)
        problems, play = self.reopen(f"{scenario[:2].lower()}.moved", moved, played.records[-1], "moved saves")
        slots = json.loads((moved / "slots.json").read_text(encoding="utf-8"))
        evidence = [f"opened {moved}", f"slots.json still names {slots['0']['session']}", f"exit {play.status}"]
        self.bench.record(scenario, "mixed, cross", problems, evidence)


def age_oot_save(file):
    if not file.exists():
        return []
    save = json.loads(file.read_text(encoding="utf-8"))
    stats = save.get("sections", {}).get("sohStats", {}).get("data", {})
    aged = [key for key in ("buildVersionMajor", "buildVersionMinor", "buildVersionPatch") if key in stats]
    for key in aged:
        stats[key] = 1
    for key in ("buildVersion", "buildVersionName"):
        if key in stats:
            stats[key] = "1.1.1"
            aged.append(key)
    file.write_text(json.dumps(save), encoding="utf-8")
    return [f"oot {key}" for key in aged]


def age_mm_save(file):
    if not file.exists():
        return []
    save = json.loads(file.read_text(encoding="utf-8"))
    aged = []
    for section in ("owlSave", "newCycleSave"):
        ship = save.get(section, {}).get("save", {}).get("shipSaveInfo", {})
        if "commitHash" in ship:
            ship["commitHash"] = [ord(letter) for letter in "0ldbu1d"] + [0]
            aged.append(f"mm {section}.commitHash")
    file.write_text(json.dumps(save), encoding="utf-8")
    return aged


ROUND_TRIPS = [("all", "oot", ""), ("none", "mm", ""), ("mixed", "oot", "dungeons,bosses"),
               ("mixed", "mm", "dungeons,bosses")]


def run_scenarios(bench, wanted):
    scenarios = Scenarios(bench)
    if "A" in wanted:
        for share, start, cross in ROUND_TRIPS:
            scenarios.round_trip(share, start, cross)
    if "B2" in wanted:
        scenarios.close_without_saving()
    if "B3" in wanted:
        scenarios.crash()
    if "B10" in wanted:
        scenarios.cycle()
    if not wanted & {"B1", "B4", "B5", "B6", "B7", "B8", "B9"}:
        return
    _, saves, played = scenarios.save_and_reopen()
    if not played.records:
        return
    if "B4" in wanted:
        scenarios.game_update(saves, played)
    if "B5" in wanted or "B6" in wanted:
        root = scenarios.slot_copy(saves, played)
        if "B6" in wanted:
            scenarios.erase_and_recreate(root, played)
    if "B7" in wanted:
        scenarios.second_window(saves, played)
    if "B8" in wanted:
        scenarios.moved_saves(saves, played, "moved", "B8 saves folder moved to another path")
    if "B9" in wanted:
        scenarios.moved_saves(saves, played, "partida \u00f1and\u00fa \u5192\u967a \u03a9\u03bc\u03ad\u03b3\u03b1",
                              "B9 saves folder with accents and non-Latin letters")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--install", type=Path, default=REPOSITORY / "x64" / "Release")
    parser.add_argument("--copy", type=Path, help="copy the install here first and play from the copy")
    parser.add_argument("--settings", type=Path, help="launcher settings; default: the install's last pool request")
    parser.add_argument("--seed", type=int, default=80302)
    parser.add_argument("--baseline", type=Path, default=REPOSITORY / "combo" / "tests" / "data" /
                        "fleet_mod_pairs.json")
    parser.add_argument("--output", type=Path, help="default: <install>/logs/journey-check")
    parser.add_argument("--only", default="A,B1,B2,B3,B4,B5,B6,B7,B8,B9,B10", help="scenarios to run, comma-separated")
    args = parser.parse_args()
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    source = args.install.resolve()
    settings = (args.settings or source / "saves" / "fleet" / "pool" / "settings.json").resolve()
    install = source
    if args.copy:
        install = args.copy.resolve()
        copy_install(source, install)
    output = (args.output or install / "logs" / "journey-check").resolve()
    output.mkdir(parents=True, exist_ok=True)
    bench = Bench(install, output, settings, args.baseline.resolve(), args.seed)
    run_scenarios(bench, set(args.only.split(",")))
    (output / "results.json").write_text(json.dumps(bench.results, indent=1), encoding="utf-8")
    failed = [result for result in bench.results if result["result"] == "FAIL"]
    print(f"{len(bench.results) - len(failed)} passed, {len(failed)} failed; results in {output / 'results.json'}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
