#!/usr/bin/env python3
r"""Generate compile_commands.json for clangd.

The Ninja generator (unlike the Visual Studio generator) doesn't locate
MSVC itself -- it just invokes whatever "cl" it finds on PATH, with
whatever INCLUDE/LIB is already set. So this locates the newest Visual
Studio install via vswhere, sources its Developer Command Prompt
environment (vcvarsall.bat x64), and runs the CMake configure inside
that environment with cl.exe pinned as the compiler. Then it normalizes
the resulting compile_commands.json (see fix_compile_commands.py) so its
paths agree with what clangd looks files up by.

Usage: generate_compile_commands.py [--build-dir build] [--drive upper|lower]
"""

import argparse
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

VSWHERE = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / (
    "Microsoft Visual Studio/Installer/vswhere.exe"
)


def find_vcvarsall() -> Path:
    if not VSWHERE.is_file():
        raise RuntimeError(f"vswhere.exe not found at {VSWHERE}")

    result = subprocess.run(
        [
            str(VSWHERE),
            "-latest",
            "-products",
            "*",
            "-requires",
            "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
            "-property",
            "installationPath",
        ],
        capture_output=True,
        text=True,
        check=True,
    )
    install_path = result.stdout.strip()
    if not install_path:
        raise RuntimeError("No Visual Studio install with the MSVC C++ toolset was found.")

    vcvarsall = Path(install_path) / "VC/Auxiliary/Build/vcvarsall.bat"
    if not vcvarsall.is_file():
        raise RuntimeError(f"vcvarsall.bat not found at {vcvarsall}")
    return vcvarsall


def msvc_environment(arch: str = "x64") -> dict[str, str]:
    """Return the environment produced by sourcing vcvarsall.bat <arch>."""
    vcvarsall = find_vcvarsall()
    command = f'"{vcvarsall}" {arch} && set'
    result = subprocess.run(command, shell=True, capture_output=True, text=True, check=True)

    env = os.environ.copy()
    for line in result.stdout.splitlines():
        if "=" not in line:
            continue
        key, _, value = line.partition("=")
        env[key] = value
    return env


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    parser.add_argument(
        "--build-dir",
        default="build_compile_commands",
        help="CMake build directory, relative to the repo root (default: build_compile_commands)",
    )
    parser.add_argument(
        "--arch",
        default="x64",
        help="architecture to pass to vcvarsall.bat (default: x64)",
    )
    parser.add_argument(
        "--drive",
        choices=("upper", "lower"),
        default="upper",
        help="drive-letter case to normalize to (default: upper)",
    )
    args = parser.parse_args(argv)

    build_dir = (ROOT / args.build_dir).resolve()
    build_dir.mkdir(parents=True, exist_ok=True)

    print(f"Sourcing MSVC Developer Command Prompt environment ({args.arch})...")
    env = msvc_environment(args.arch)

    configure_cmd = [
        "cmake",
        "-S",
        str(ROOT),
        "-B",
        str(build_dir),
        "-G",
        "Ninja",
        "-DCMAKE_C_COMPILER=cl.exe",
        "-DCMAKE_CXX_COMPILER=cl.exe",
        "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
    ]
    print("Running:", " ".join(configure_cmd))
    result = subprocess.run(configure_cmd, env=env)
    if result.returncode != 0:
        print("Error: CMake configure failed.")
        return result.returncode

    compile_commands = build_dir / "compile_commands.json"
    if not compile_commands.is_file():
        print(f"Error: {compile_commands} was not generated.")
        return 1

    fix_script = Path(__file__).resolve().parent / "fix_compile_commands.py"
    fix_cmd = [sys.executable, str(fix_script), str(compile_commands), "--drive", args.drive]
    print("Running:", " ".join(fix_cmd))
    result = subprocess.run(fix_cmd)
    return result.returncode


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
