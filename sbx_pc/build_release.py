
from __future__ import annotations

import re
import shutil
import subprocess
import sys
import tarfile
import zipfile
from pathlib import Path


# ------------------------------------------------------------
# Configuration
# ------------------------------------------------------------

ROOT = Path(__file__).resolve().parent

PRESET = (
    sys.argv[1]
    if len(sys.argv) > 1
    else "win-amd64-relwithdebinfo"
)

VERSION = input("Enter release version (e.g. 0.1.0): ").strip()

if not VERSION:
    VERSION = "0.0.0"

if not re.fullmatch(r"[A-Za-z0-9._-]+", VERSION):
    print("ERROR: Invalid version. Use only letters, numbers, dots, _ or -.")
    input("Press Enter to close...")
    raise SystemExit(1)


BUILD = ROOT / "out" / "build" / PRESET

# The source assets directory is a sibling of sbx_pc.
SOURCE_ASSETS = ROOT.parent / "assets"

PATCH_DATA = SOURCE_ASSETS / "PATCH_DATA"
ADDON_DATA = SOURCE_ASSETS / "ADDON_DATA"

RELEASE_DIR = ROOT / "release"

WIN_DIR = (
    RELEASE_DIR / f"sbx-v{VERSION}-win-amd64"
)
WIN_ZIP = (
    RELEASE_DIR / f"sbx-v{VERSION}-win-amd64.zip"
)
ASSETS_ZIP = RELEASE_DIR / f"sbx-v{VERSION}-assets.zip"

# The Linux build from build.bat (WSL), with the matching preset.
# Packaged when it exists; skipped with a notice when it doesn't.
LINUX_PRESET = PRESET.replace("win-", "linux-", 1)
LINUX_BUILD = ROOT / "out" / "build" / LINUX_PRESET
LINUX_DIR = (
    RELEASE_DIR / f"sbx-v{VERSION}-linux-amd64"
)
LINUX_TAR = (
    RELEASE_DIR / f"sbx-v{VERSION}-linux-amd64.tar.gz"
)

# Existing test deployment.
TEST_DIR = ROOT / "release_test" / "sbx"
TEST_ASSETS = TEST_DIR / "assets"

# These existing game files/directories must never be deleted.
PRESERVED_ITEMS = {
    "data",
    "$systemupdate",
    "default.xex",
}


# ------------------------------------------------------------
# General helpers
# ------------------------------------------------------------

def remove_path(path: Path) -> None:
    """Remove a file, symlink, or directory if it exists."""
    if path.is_symlink() or path.is_file():
        path.unlink()
    elif path.is_dir():
        shutil.rmtree(path)


def copy_tree_contents(
    source: Path,
    destination: Path,
) -> None:
    """Copy a directory's contents into destination."""
    if not source.is_dir():
        raise FileNotFoundError(
            f"Source directory not found: {source}"
        )

    destination.mkdir(parents=True, exist_ok=True)

    for item in sorted(source.rglob("*")):
        if item.is_symlink():
            raise RuntimeError(
                f"Refusing to copy symlink: {item}"
            )

        relative = item.relative_to(source)

        target = destination / relative

        if item.is_dir():
            target.mkdir(parents=True, exist_ok=True)

        elif item.is_file():
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(item, target)


# The sbx.toml a release starts with (the F4 menu's Save keeps adding to it).
RELEASE_SETTINGS = """# Shutoko Battle X settings, loaded at every start.
# Written by the Save button in the F4 menu; safe to edit by hand while the
# game is closed. One setting per line: name = value (strings in quotes).
# Launch options (--name=value) and REX_<NAME> variables win over this file.

# Online / General
online_backend = "eos"
online_log = true
online_name = ""
"""


def write_release_settings(release_dir: Path) -> None:
    """Write the release's starting sbx.toml."""
    with (release_dir / "sbx.toml").open("w", encoding="utf-8", newline="\n") as file:
        file.write(RELEASE_SETTINGS)

    print("Wrote sbx.toml (online_backend = eos).")


def copy_eos_config(build_dir: Path, release_dir: Path) -> None:
    """Copy eos/config.ini (EOS credentials, git-ignored) if the build has it."""
    runtimes = list(build_dir.glob("EOSSDK-*.dll")) + list(
        build_dir.glob("libEOSSDK-*.so")
    )

    if not runtimes:
        print(
            "No EOS SDK runtime beside the build (built without "
            "thirdparty/eos_sdk?): online play falls back to LAN."
        )

    config = build_dir / "eos" / "config.ini"

    if not config.is_file():
        print("No eos/config.ini beside the build: online_backend = eos won't work.")
        return

    (release_dir / "eos").mkdir(parents=True, exist_ok=True)
    shutil.copy2(config, release_dir / "eos" / "config.ini")
    print("Copied eos/config.ini.")


def create_run_bat(destination: Path) -> None:
    content = r"""@echo off

rem Set the working directory to the folder containing this script.
cd /d "%~dp0"
set "ARGS=--game_data_root assets"
rem Launch SBX with the default arguments and any additional arguments supplied.
rem Example: "run.bat --fullscreen=false --width=2560 --height=1440 --new_music_roll=0.5"
sbx.exe %ARGS% %*
"""

    launcher = destination / "run.bat"
    launcher.write_text(content, encoding="utf-8")
    print(f"Created: {launcher}")


def validate_inputs() -> None:
    """Check required build, source asset, and test deployment paths."""
    required_paths = [
        BUILD / "sbx.exe",
        PATCH_DATA,
        ADDON_DATA,
        TEST_ASSETS / "default.xex",
        TEST_ASSETS / "DATA",
        TEST_ASSETS / "$SystemUpdate",
    ]

    missing = [
        path for path in required_paths
        if not path.exists()
    ]

    if missing:
        details = "\n".join(f"  - {path}" for path in missing)
        raise FileNotFoundError(
            f"Required paths are missing:\n{details}"
        )

    if not (BUILD / "sbx.exe").is_file():
        raise FileNotFoundError(
            f"Executable is not a file: {BUILD / 'sbx.exe'}"
        )

    if not PATCH_DATA.is_dir():
        raise NotADirectoryError(PATCH_DATA)

    if not ADDON_DATA.is_dir():
        raise NotADirectoryError(ADDON_DATA)

    if not (TEST_ASSETS / "default.xex").is_file():
        raise FileNotFoundError(
            TEST_ASSETS / "default.xex"
        )

    if not (TEST_ASSETS / "DATA").is_dir():
        raise NotADirectoryError(TEST_ASSETS / "DATA")

    if not (TEST_ASSETS / "$SystemUpdate").is_dir():
        raise NotADirectoryError(
            TEST_ASSETS / "$SystemUpdate"
        )


# ------------------------------------------------------------
# Windows release package
# ------------------------------------------------------------

def package_windows() -> None:
    """Create the Windows release directory and ZIP."""
    print("\nPackaging Windows release...")

    remove_path(WIN_DIR)
    WIN_DIR.mkdir(parents=True, exist_ok=True)

    # Copy the executable.
    shutil.copy2(
        BUILD / "sbx.exe",
        WIN_DIR / "sbx.exe",
    )

    # Copy DLL dependencies located beside the built executable.
    dlls = sorted(BUILD.glob("*.dll"))

    for dll in dlls:
        if dll.is_symlink():
            raise RuntimeError(
                f"Refusing to copy symlink: {dll}"
            )

        shutil.copy2(dll, WIN_DIR / dll.name)

    print(f"Copied executable and {len(dlls)} DLL(s).")

    copy_eos_config(BUILD, WIN_DIR)
    write_release_settings(WIN_DIR)

    # Keep the existing generated launcher, if present.
    optional_launcher = BUILD / "run_sbx.bat"

    if optional_launcher.is_file():
        shutil.copy2(
            optional_launcher,
            WIN_DIR / optional_launcher.name,
        )

    # Generate our simple editable launcher before creating the ZIP.
    create_run_bat(WIN_DIR)

    # Replace the ZIP for this version.
    remove_path(WIN_ZIP)

    with zipfile.ZipFile(
        WIN_ZIP,
        mode="w",
        compression=zipfile.ZIP_DEFLATED,
        compresslevel=9,
    ) as archive:
        for item in sorted(WIN_DIR.rglob("*")):
            if item.is_symlink():
                raise RuntimeError(
                    f"Refusing to package symlink: {item}"
                )

            if item.is_file():
                archive.write(
                    item,
                    item.relative_to(WIN_DIR).as_posix(),
                )

    print(f"Created: {WIN_ZIP}")


# ------------------------------------------------------------
# Linux release package
# ------------------------------------------------------------

def create_run_sh(destination: Path) -> None:
    content = """#!/bin/sh
# Launch SBX from the folder containing this script, with any options given.
# Example: ./run.sh --fullscreen=false --width=2560 --height=1440 --new_music_roll=0.5
cd "$(dirname "$0")"
exec ./sbx "$@"
"""

    launcher = destination / "run.sh"
    # Linux line endings, whatever this script runs on.
    launcher.write_text(content, encoding="utf-8", newline="\n")
    print(f"Created: {launcher}")


def strip_debug_info(files: list[Path]) -> None:
    """
    Strip the debug info from the Linux binaries in WSL, which the
    RelWithDebInfo build embeds (Windows keeps it in a PDB). The package
    still works unstripped, only larger, so a failure is a notice.
    """
    if not files:
        return

    if sys.platform == "win32":
        wsl = shutil.which("wsl")
        if wsl is None:
            print("WSL not found: Linux binaries left unstripped.")
            return
        command = [
            wsl, "--cd", str(files[0].parent), "-e",
            "strip", "--strip-debug", *[f.name for f in files],
        ]
    else:
        command = ["strip", "--strip-debug", *[str(f) for f in files]]

    result = subprocess.run(command)
    if result.returncode != 0:
        print("strip failed: Linux binaries left unstripped.")
    else:
        print(f"Stripped debug info from {len(files)} file(s).")


def package_linux() -> bool:
    """
    Create the Linux release directory and .tar.gz (a tar keeps the
    executable bits a ZIP made on Windows would lose). Returns False
    when there's no Linux build to package.
    """
    print("\nPackaging Linux release...")

    if not (LINUX_BUILD / "sbx").is_file():
        print(f"No Linux build at {LINUX_BUILD / 'sbx'}: skipped.")
        print("build.bat builds it in WSL.")
        return False

    remove_path(LINUX_DIR)
    LINUX_DIR.mkdir(parents=True, exist_ok=True)

    shutil.copy2(LINUX_BUILD / "sbx", LINUX_DIR / "sbx")

    # The shared libraries sbx loads from its own folder ($ORIGIN).
    libraries = sorted(LINUX_BUILD.glob("*.so"))

    for library in libraries:
        if library.is_symlink():
            raise RuntimeError(
                f"Refusing to copy symlink: {library}"
            )

        shutil.copy2(library, LINUX_DIR / library.name)

    print(f"Copied executable and {len(libraries)} shared library(s).")

    copy_eos_config(LINUX_BUILD, LINUX_DIR)
    write_release_settings(LINUX_DIR)

    strip_debug_info(
        [LINUX_DIR / "sbx"]
        + [LINUX_DIR / library.name for library in libraries]
    )

    create_run_sh(LINUX_DIR)

    remove_path(LINUX_TAR)

    executables = {"sbx", "run.sh"}

    with tarfile.open(LINUX_TAR, mode="w:gz", compresslevel=9) as archive:
        for item in sorted(LINUX_DIR.rglob("*")):
            if item.is_symlink():
                raise RuntimeError(
                    f"Refusing to package symlink: {item}"
                )

            if not item.is_file():
                continue

            info = archive.gettarinfo(
                item,
                arcname=item.relative_to(LINUX_DIR).as_posix(),
            )
            executable = (
                item.name in executables or item.suffix == ".so"
            )
            info.mode = 0o755 if executable else 0o644
            info.uid = info.gid = 0
            info.uname = info.gname = ""

            with item.open("rb") as data:
                archive.addfile(info, data)

    print(f"Created: {LINUX_TAR}")
    return True


# ------------------------------------------------------------
# Assets ZIP
# ------------------------------------------------------------

def add_assets_to_zip(
    archive: zipfile.ZipFile,
    source: Path,
    archive_folder: str,
) -> None:
    """Add files under assets/<archive_folder>/ to the ZIP."""
    for item in sorted(source.rglob("*")):
        if item.is_symlink():
            raise RuntimeError(
                f"Refusing to package symlink: {item}"
            )

        if not item.is_file():
            continue

        relative = item.relative_to(source)

        archive_name = (
            Path("assets") / archive_folder / relative
        ).as_posix()

        archive.write(item, archive_name)


def package_assets() -> None:
    """Create the versioned assets ZIP."""
    print("\nPackaging assets...")

    remove_path(ASSETS_ZIP)

    with zipfile.ZipFile(
        ASSETS_ZIP,
        mode="w",
        compression=zipfile.ZIP_DEFLATED,
        compresslevel=9,
    ) as archive:
        add_assets_to_zip(
            archive,
            PATCH_DATA,
            "PATCH_DATA",
        )

        add_assets_to_zip(
            archive,
            ADDON_DATA,
            "ADDON_DATA",
        )

    print(f"Created: {ASSETS_ZIP}")


# ------------------------------------------------------------
# Test deployment cleanup
# ------------------------------------------------------------

def clean_test_directory() -> None:
    """
    Clean the existing test deployment while preserving:
      assets/DATA/
      assets/$SystemUpdate/
      assets/default.xex

    The contents of DATA and $SystemUpdate are not modified.
    """
    print("\nCleaning test deployment...")

    if not TEST_DIR.is_dir():
        raise NotADirectoryError(TEST_DIR)

    if not TEST_ASSETS.is_dir():
        raise NotADirectoryError(TEST_ASSETS)

    # Remove everything in the deployment root except assets/.
    for item in TEST_DIR.iterdir():
        if item.name.lower() == "assets":
            continue

        print(f"Removing: {item}")
        remove_path(item)

    # Remove everything inside assets except the three preserved items.
    for item in TEST_ASSETS.iterdir():
        if item.name.lower() in PRESERVED_ITEMS:
            print(f"Preserving: {item}")
            continue

        print(f"Removing: {item}")
        remove_path(item)

    # Verify that the preserved game data still exists.
    assert (TEST_ASSETS / "default.xex").is_file()
    assert (TEST_ASSETS / "DATA").is_dir()
    assert (TEST_ASSETS / "$SystemUpdate").is_dir()


# ------------------------------------------------------------
# Test deployment
# ------------------------------------------------------------

def deploy_test_build() -> None:
    """Deploy the release files and source assets to release_test/sbx."""
    print("\nDeploying test build...")

    TEST_DIR.mkdir(parents=True, exist_ok=True)
    TEST_ASSETS.mkdir(parents=True, exist_ok=True)

    # Copy the packaged executable, DLLs, launchers, settings and eos/.
    for item in sorted(WIN_DIR.iterdir()):
        if item.is_symlink():
            raise RuntimeError(
                f"Refusing to deploy symlink: {item}"
            )

        if item.is_file():
            shutil.copy2(item, TEST_DIR / item.name)

        elif item.is_dir():
            copy_tree_contents(item, TEST_DIR / item.name)

    copy_tree_contents(
        PATCH_DATA,
        TEST_ASSETS / "PATCH_DATA",
    )

    # Copy ADDON_DATA normally.
    copy_tree_contents(
        ADDON_DATA,
        TEST_ASSETS / "ADDON_DATA",
    )

    # Ensure the preserved game files/directories still exist.
    assert (TEST_ASSETS / "default.xex").is_file()
    assert (TEST_ASSETS / "DATA").is_dir()
    assert (TEST_ASSETS / "$SystemUpdate").is_dir()

    print(f"Test deployment ready: {TEST_DIR}")


# ------------------------------------------------------------
# Main
# ------------------------------------------------------------

def main() -> int:
    print("SBX Release Packager")
    print(f"Version: {VERSION}")
    print(f"Preset:  {PRESET}")
    print(f"Build:   {BUILD}")
    print()

    validate_inputs()
    RELEASE_DIR.mkdir(parents=True, exist_ok=True)

    package_windows()
    linux_packaged = package_linux()
    package_assets()

    clean_test_directory()
    deploy_test_build()

    print("\nRelease packaging complete.")
    print(f"Windows folder: {WIN_DIR}")
    print(f"Windows ZIP:    {WIN_ZIP}")
    if linux_packaged:
        print(f"Linux folder:  {LINUX_DIR}")
        print(f"Linux TAR:     {LINUX_TAR}")
    else:
        print("Linux:         skipped (no Linux build)")
    print(f"Assets ZIP:    {ASSETS_ZIP}")
    print(f"Test build:    {TEST_DIR}")
    print(f"Launcher:      {TEST_DIR / 'run.bat'}")

    return 0


if __name__ == "__main__":
    try:
        exit_code = main()
    except Exception as exc:
        print(f"\nERROR: {exc}")
        exit_code = 1

    if exit_code != 0:
        input("Press Enter to close...")

    raise SystemExit(exit_code)
