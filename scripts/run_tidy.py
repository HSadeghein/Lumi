"""Runs clang-tidy (rules in .clang-tidy) over engine sources, in parallel.

    python scripts/run_tidy.py               files changed since HEAD (+ untracked)
    python scripts/run_tidy.py --all         every .cpp in src/ and tests/
    python scripts/run_tidy.py src/sim/systems.cpp ...

Exit code 1 if any warning points into src/ or tests/; third-party headers
are ignored. Called by scripts/check.ps1.

clang-tidy cannot read MSVC precompiled headers, so this writes a copy of
build/compile_commands.json with the PCH flags removed to build/tidy/ and
points clang-tidy at that.
"""

import concurrent.futures
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"
TIDY_DB_DIR = BUILD / "tidy"
SCOOP_TIDY = pathlib.Path.home() / "scoop/apps/llvm/current/bin/clang-tidy.exe"

# MSVC flags that use the binary .pch clang cannot read.
PCH_FLAGS = re.compile(r"\s/(Yu|Fp)\S*")
# Keyed on the checkout's own folder name, so renaming the folder cannot
# silently leave clang-tidy checking nothing.
OWN_CODE = re.compile(rf"[/\\]{re.escape(ROOT.name)}[/\\](src|tests)[/\\]", re.IGNORECASE)
DIAGNOSTIC = re.compile(r"^(.*?):(\d+):(\d+): (warning|error): (.*)$")


def find_clang_tidy():
    found = shutil.which("clang-tidy")
    if found:
        return found
    if SCOOP_TIDY.exists():
        return str(SCOOP_TIDY)
    sys.exit("clang-tidy not found: install LLVM or put clang-tidy on PATH")


def write_tidy_database():
    source = BUILD / "compile_commands.json"
    if not source.exists():
        sys.exit("build/compile_commands.json missing: configure the build first")
    entries = json.loads(source.read_text())
    for entry in entries:
        entry["command"] = PCH_FLAGS.sub("", entry["command"])
    TIDY_DB_DIR.mkdir(parents=True, exist_ok=True)
    (TIDY_DB_DIR / "compile_commands.json").write_text(json.dumps(entries, indent=1))
    return {os.path.normcase(os.path.abspath(e["file"])) for e in entries}


def changed_files():
    def git(*args):
        result = subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True)
        return result.stdout.split()

    files = set(git("diff", "--name-only", "HEAD"))
    files |= set(git("ls-files", "--others", "--exclude-standard"))
    return sorted(files)


def lint(tidy, path):
    result = subprocess.run(
        [tidy, "-p", str(TIDY_DB_DIR), "--quiet", path],
        cwd=ROOT, capture_output=True, text=True)
    findings = []
    lines = (result.stdout + result.stderr).splitlines()
    for i, line in enumerate(lines):
        match = DIAGNOSTIC.match(line)
        if match and OWN_CODE.search(os.path.abspath(match.group(1))):
            findings.append(line)
    return findings


def main(argv):
    tidy = find_clang_tidy()
    known = write_tidy_database()

    if "--all" in argv:
        candidates = [str(p) for d in ("src", "tests") for p in (ROOT / d).rglob("*.cpp")]
    elif argv:
        candidates = argv
    else:
        candidates = changed_files()

    # Only translation units that are in the build can be linted; a changed
    # header is covered by the .cpp files that include it.
    files = [str(ROOT / f) for f in candidates
             if f.endswith(".cpp")
             and os.path.normcase(os.path.abspath(ROOT / f)) in known]
    if not files:
        print("clang-tidy: no changed source files to lint")
        return 0

    findings = set()
    with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count()) as pool:
        for result in pool.map(lambda f: lint(tidy, f), files):
            findings.update(result)

    for finding in sorted(findings):
        print(finding)
    print(f"clang-tidy: {len(files)} file(s), {len(findings)} finding(s)")
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
