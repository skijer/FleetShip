"""Check that both game modules of an assembled Linux package can load into the Fleet host.

The host loads first, so a library it carries shadows the copy of the same name in a game folder.
A game symbol that only the shadowed copy defines makes dlopen fail on the player's machine.
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

GAME_MODULES = {"Ship": "libsoh.so", "2Ship": "lib2ship.so"}
# The player's session and GPU driver need their own build of these, never the build machine's.
SYSTEM_ONLY_PREFIXES = ("libwayland-", "libpulse", "libX", "libxcb", "libxkbcommon", "libdecor", "libsystemd",
                        "libdbus", "libGL", "libEGL", "libdrm", "libgbm", "libasound")
UNIQUE_BINDING = "u"
# fmt names its ABI in an inline namespace, mangled as 3fmt2v9 for v9 or 3fmt3v12 for v12.
FMT_NAMESPACE = re.compile(r"3fmt(\d)v")


def read_symbols(library, selection):
    listing = subprocess.run(["nm", "-D", selection, str(library)], capture_output=True, text=True, check=True)
    symbols = {}
    for line in listing.stdout.splitlines():
        fields = line.split()
        if len(fields) >= 2:
            symbols[fields[-1].split("@")[0]] = fields[-2]
    return symbols


def list_libraries(folder):
    return [path for path in folder.iterdir() if path.is_file() and ".so" in path.name]


def read_defined(libraries):
    defined = set()
    for library in libraries:
        defined |= read_symbols(library, "--defined-only").keys()
    return defined


def find_unloadable_symbols(package, host_defined):
    host_names = {library.name for library in list_libraries(package)}
    problems = []
    for folder, module in GAME_MODULES.items():
        shadowed = [library for library in list_libraries(package / folder) if library.name in host_names]
        needed = read_symbols(package / folder / module, "--undefined-only").keys()
        for symbol in sorted((needed & read_defined(shadowed)) - host_defined):
            problems.append(f"{folder}/{module} needs {symbol}, which the host's libraries do not define")
    return problems


def find_system_libraries(package):
    return [f"{library.name} is bundled, but must come from the player's system"
            for library in sorted(list_libraries(package)) if library.name.startswith(SYSTEM_ONLY_PREFIXES)]


# glibc keeps one copy of a unique symbol per process, so the games would share these objects.
def find_shared_unique_symbols(package, host_defined):
    unique = [{symbol for symbol, binding in read_symbols(package / folder / module, "--defined-only").items()
               if binding == UNIQUE_BINDING} for folder, module in GAME_MODULES.items()]
    return sorted((unique[0] & unique[1]) - host_defined)


def read_fmt_versions(library):
    symbols = read_symbols(library, "--defined-only").keys() | read_symbols(library, "--undefined-only").keys()
    versions = set()
    for symbol in symbols:
        for match in FMT_NAMESPACE.finditer(symbol):
            versions.add(symbol[match.end():match.end() + int(match.group(1)) - 1])
    return versions


# A game hands its spdlog formatter to the host's logger, and spdlog's buffers change layout between fmt releases.
def find_logging_mismatches(package):
    host = set()
    for library in [package / "fleet", *list_libraries(package)]:
        host |= read_fmt_versions(library)
    problems = []
    for folder, module in GAME_MODULES.items():
        game = read_fmt_versions(package / folder / module)
        if host and game and game != host:
            problems.append(f"{folder}/{module} logs through fmt v{'/v'.join(sorted(game))}, but the host through "
                            f"fmt v{'/v'.join(sorted(host))}; build all three against the same spdlog")
    return problems


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path, help="the assembled Fleet folder holding fleet, Ship and 2Ship")
    args = parser.parse_args()

    host_defined = read_defined([args.package / "fleet", *list_libraries(args.package)])
    problems = (find_unloadable_symbols(args.package, host_defined) + find_system_libraries(args.package) +
                find_logging_mismatches(args.package))
    shared_unique = find_shared_unique_symbols(args.package, host_defined)
    if shared_unique:
        print(f"::warning::{len(shared_unique)} unique symbols are shared by both games, such as {shared_unique[0]}; "
              "build the games with -fno-gnu-unique")
    for problem in problems:
        print(f"::error::{problem}")
    sys.exit(1 if problems else 0)


if __name__ == "__main__":
    main()
