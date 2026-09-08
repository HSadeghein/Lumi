#!/usr/bin/env python3
r"""Normalize paths in a compile_commands.json for clangd.

clangd looks up a file in the database by path, then replaces the command's
input filename with it. If the two spellings differ -- a `C:/` in the "file"
field against a `c:/` in the command, say -- the replacement silently fails and
clangd appends the path as a *second* source, which fails as:

    Cannot specify '/Fo...obj' when compiling multiple source files

The file then gets fallback flags, so cross-file features like rename break.
This rewrites every path in the database to forward slashes with a consistent
drive letter, so the "file" field and the command always agree.

Python port of FixCompileCommands.bat. Two differences: the .bat only touched
`X:\` forms (leaving already-forward-slashed "file" fields inconsistent, the
bug above), and it did a raw text replace that also mangled escaped quotes
inside command lines (e.g. -I\"c:/Program Files/...\"). This parses the JSON.

Also drops entries under extern/ -- vendored dependencies (e.g.
SDL_shadercross's bundled DirectXShaderCompiler/LLVM tree) are exported into
the same compile_commands.json but dwarf the project's own sources, so
clangd's background indexer ends up indexing thousands of unrelated TUs.

Usage: fix_compile_commands.py <path_to_compile_commands.json> [--drive upper|lower]
"""

import argparse
import json
import re
import sys
from pathlib import Path

DRIVE = re.compile(r"([A-Za-z]):[\/]")
EXTERN = re.compile(r"[\/\\]extern[\/\\]")


def normalize(value: str, upper: bool) -> str:
    value = DRIVE.sub(
        lambda m: (m.group(1).upper() if upper else m.group(1).lower()) + ":/", value
    )
    return value.replace("\\\\", "/").replace("\\", "/")


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    parser.add_argument("path", type=Path, help="path to compile_commands.json")
    parser.add_argument(
        "--drive",
        choices=("upper", "lower"),
        default="upper",
        help="drive-letter case to normalize to (default: upper)",
    )
    args = parser.parse_args(argv)

    if not args.path.is_file():
        print(f"Error: File not found: {args.path}")
        return 1

    upper = args.drive == "upper"
    entries = json.loads(args.path.read_text(encoding="utf-8"))

    original_count = len(entries)
    entries = [e for e in entries if not EXTERN.search(e.get("file", ""))]
    dropped = original_count - len(entries)

    changed = 0
    for entry in entries:
        for key in ("directory", "file", "output", "command"):
            original = entry.get(key)
            if isinstance(original, str):
                fixed = normalize(original, upper)
                if fixed != original:
                    entry[key] = fixed
                    changed += 1
        arguments = entry.get("arguments")
        if isinstance(arguments, list):
            for i, argument in enumerate(arguments):
                fixed = normalize(argument, upper)
                if fixed != argument:
                    arguments[i] = fixed
                    changed += 1

    args.path.write_text(json.dumps(entries, indent=2), encoding="utf-8")

    print(f"Dropped {dropped} extern/ entr{'y' if dropped == 1 else 'ies'}.")
    print(f"Normalized {changed} field(s) across {len(entries)} entries ({args.drive}).")
    print(f"Done: {args.path}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
