#!/usr/bin/env python3
"""Small compatibility entry point for the CMake based GCL build.

The script is only a build/install launcher. GCL itself and its runtime are C.

Usage:
  python3 src/makefile.py                 configure and build GCL
  python3 src/makefile.py install         build and install GCL
  python3 src/makefile.py uninstall       remove the user-local installation
  python3 src/makefile.py build --headless
"""

from __future__ import annotations

import argparse
import os
import platform
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TEMP_ROOT = ROOT / "_temp"
SYSTEM = platform.system().lower()
PLATFORM_DIR = "gnuLinux" if SYSTEM == "linux" else SYSTEM
BUILD_DIR = TEMP_ROOT / "cmake-build" / PLATFORM_DIR


def run(command: list[str], *, cwd: Path | None = None) -> None:
    print("[gcl] $ " + " ".join(command), flush=True)
    try:
        subprocess.run(command, cwd=cwd, check=True)
    except FileNotFoundError as exc:
        raise SystemExit(f"[gcl] required command not found: {command[0]}") from exc
    except subprocess.CalledProcessError as exc:
        raise SystemExit(exc.returncode)


def cmake_options(args: argparse.Namespace) -> list[str]:
    return [
        f"-DCMAKE_BUILD_TYPE={args.type}",
        f"-DGCL_GRAPHICS={'OFF' if args.headless else 'ON'}",
        f"-DGCL_BOX3D={'OFF' if args.no_box3d else 'ON'}",
        f"-DGCL_FETCH_DEPS={'OFF' if args.no_fetch else 'ON'}",
    ]


def configure_and_build(args: argparse.Namespace) -> Path:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    run(["cmake", "-S", str(ROOT), "-B", str(BUILD_DIR), *cmake_options(args)])
    command = ["cmake", "--build", str(BUILD_DIR), "--parallel"]
    if args.parallel:
        command.append(str(args.parallel))
    run(command)
    return BUILD_DIR / "bin"


def install_paths() -> tuple[Path, Path, Path]:
    if SYSTEM == "windows":
        base = Path(os.environ.get("LOCALAPPDATA", Path.home() / "AppData/Local"))
        prefix = base / "Programs" / "GCL"
        launcher = base / "GCL" / "bin"
        template_root = base / "GCL" / "templates"
    else:
        home = Path.home()
        if hasattr(os, "geteuid") and os.geteuid() == 0:
            prefix = Path("/usr/local/lib/gnuchan/gcl")
            launcher = Path("/usr/local/bin")
            template_root = Path("/usr/local/share/gcl/templates")
        else:
            prefix = home / ".local/lib/gnuchan/gcl"
            launcher = home / ".local/bin"
            template_root = home / ".local/share/gcl/templates"
    return prefix, launcher, template_root


def install_template_link(prefix: Path, template_root: Path) -> None:
    """Expose the installed current-platform runtime as its local export template."""
    name = "windows-x86_64" if SYSTEM == "windows" else "linux-x86_64"
    destination = template_root / name
    template_root.mkdir(parents=True, exist_ok=True)
    if SYSTEM == "windows":
        destination.mkdir(parents=True, exist_ok=True)
        exe = "gcl.exe"
        shutil.copy2(prefix / exe, destination / exe)
        source_lib = prefix / "Library"
        target_lib = destination / "Library"
        if target_lib.exists():
            shutil.rmtree(target_lib)
        if source_lib.exists():
            shutil.copytree(source_lib, target_lib)
    else:
        if destination.is_symlink() or destination.exists():
            if destination.is_symlink() and destination.resolve() == prefix.resolve():
                return
            if destination.is_dir() and not destination.is_symlink():
                shutil.rmtree(destination)
            else:
                destination.unlink()
        destination.symlink_to(os.path.relpath(prefix, template_root))


def install(args: argparse.Namespace) -> None:
    prefix, launcher_dir, template_root = install_paths()
    configure_and_build(args)
    run(["cmake", "--install", str(BUILD_DIR), "--prefix", str(prefix)])

    if SYSTEM == "windows":
        install_template_link(prefix, template_root)
        print(f"[gcl] installed: {prefix / 'gcl.exe'}", flush=True)
    else:
        launcher_dir.mkdir(parents=True, exist_ok=True)
        for name in ("gcl", "run"):
            launcher = launcher_dir / name
            if launcher.exists() or launcher.is_symlink():
                if not launcher.is_symlink() or launcher.resolve() != (prefix / "gcl").resolve():
                    raise SystemExit(f"[gcl] refusing to replace unrelated file: {launcher}")
                launcher.unlink()
            launcher.symlink_to(os.path.relpath(prefix / "gcl", launcher_dir))
        install_template_link(prefix, template_root)
        if not args.headless:
            applications = Path.home() / ".local/share/applications"
            if hasattr(os, "geteuid") and os.geteuid() == 0:
                applications = Path("/usr/share/applications")
            applications.mkdir(parents=True, exist_ok=True)
            icon = prefix / "assets/logo.png"
            applications.joinpath("gcl.desktop").write_text(
                "[Desktop Entry]\n"
                "Type=Application\n"
                "Name=GCL\n"
                f"Exec={prefix / 'gcl'} -ide\n"
                f"Icon={icon}\n"
                "Terminal=false\n"
                "Categories=Development;IDE;\n",
                encoding="utf-8",
            )
        launcher = launcher_dir / "gcl"
        print(f"[gcl] installed: {launcher}", flush=True)
        print(f"[gcl] local export template: {template_root / 'linux-x86_64'}", flush=True)
        if str(launcher_dir) not in os.environ.get("PATH", "").split(os.pathsep):
            print(f"[gcl] add to PATH if needed: export PATH=\"{launcher_dir}:$PATH\"", flush=True)


def uninstall() -> None:
    prefix, launcher_dir, template_root = install_paths()
    aliases = ("gcl.exe",) if SYSTEM == "windows" else ("gcl", "run")
    for name in aliases:
        launcher = launcher_dir / name
        if launcher.is_symlink() or launcher.is_file():
            if SYSTEM != "windows" and launcher.is_symlink():
                try:
                    if launcher.resolve() != (prefix / "gcl").resolve():
                        continue
                except OSError:
                    continue
            launcher.unlink()
    if prefix.exists():
        shutil.rmtree(prefix)
    template = template_root / ("windows-x86_64" if SYSTEM == "windows" else "linux-x86_64")
    if template.is_symlink():
        template.unlink()
    elif template.exists():
        shutil.rmtree(template)
    if SYSTEM != "windows":
        desktop = Path.home() / ".local/share/applications/gcl.desktop"
        if hasattr(os, "geteuid") and os.geteuid() == 0:
            desktop = Path("/usr/share/applications/gcl.desktop")
        desktop.unlink(missing_ok=True)
    print(f"[gcl] removed installation: {prefix}", flush=True)


def main() -> int:
    parser = argparse.ArgumentParser(description="Configure and build/install GCL with CMake")
    parser.add_argument("command", nargs="?", choices=("build", "install", "uninstall"), default="build")
    parser.add_argument("--headless", action="store_true", help="build without Raylib or the IDE")
    parser.add_argument("--no-box3d", action="store_true", help="omit the Box3D native module")
    parser.add_argument("--no-fetch", action="store_true", help="do not download missing dependencies")
    parser.add_argument("--type", default="Release", help="CMake build type (default: Release)")
    parser.add_argument("--parallel", type=int, help="number of parallel build jobs")
    args = parser.parse_args()

    if args.command == "uninstall":
        uninstall()
        return 0
    if args.command == "install":
        install(args)
        return 0
    configure_and_build(args)
    print(f"[gcl] output: {BUILD_DIR / 'bin'}", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
