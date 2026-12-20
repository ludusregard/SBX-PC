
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
REMAP = SOURCE_ASSETS / "REMAP"

# The launcher's text, one file per language (docs/launcher.md, "Languages").
LAUNCHER_TEXT = ROOT / "data" / "LAUNCHER"

# The table schema the engine ships with (addresses and layouts, no game data),
# and its corrections for the other disc (deltas over its data).
TABLES_XML = ROOT / "data" / "TABLES.xml"
TABLE_CORRECTIONS = ROOT / "data" / "itc_corrections"
TABLE_KEYS = ROOT / "data" / "KEYS.xml"  # the stock ids' labels the dumps show
# The unpacked game data's layout (ids and paths) and the leaderboards' expected
# hashes (hashes only, once made with sbx --write-stock-hashes): docs/loose_layout.md.
LOOSE_LAYOUT = ROOT / "data" / "LOOSE_LAYOUT.tsv"
STOCK_HASHES = ROOT / "data" / "STOCK_HASHES.tsv"

# The launcher layout (docs/launcher.md, "Layout"): the launcher at the root,
# the game folder SBX beside it with the engine, its settings and content.
GAME_FOLDER = "SBX"

GAME_XML = """<?xml version="1.0" encoding="utf-8"?>
<!-- A game folder for the launcher: the engine it starts and the content it reads. -->
<Game Id="sbx" Name="Shutokou Battle X" Engine="sbx_pc.exe" Content="ASSETS" Schema="1">
  <Disc Id="sbx"/>
  <Disc Id="itc"/>
</Game>
"""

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

# The Windows test install: the release as a player unpacks it. Its disc
# install (SBX/ASSETS but REMAP, SBX/install.xml) stays between runs.
TEST_DIR = ROOT / "release_test" / "sbx"
TEST_GAME = TEST_DIR / GAME_FOLDER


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


def copy_file(source: Path, destination: Path) -> None:
    if source.is_symlink():
        raise RuntimeError(f"Refusing to copy symlink: {source}")
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source, destination)


# The sbx.toml a release starts with (the F4 menu's Save keeps adding to it).
RELEASE_SETTINGS = """# Shutoko Battle X settings, loaded at every start.
# Written by the Save button in the F4 menu; safe to edit by hand while the
# game is closed. One setting per line: name = value (strings in quotes).
# Launch options (--name=value) and SBX_<NAME> variables win over this file.

# Online / General
online_backend = "eos"
online_log = true
"""


def write_game_folder_files(game_dir: Path) -> None:
    """Write the game folder's manifest and starting sbx.toml, and copy TABLES.xml, its corrections, KEYS.xml and the
    loose layout files."""
    with (game_dir / "game.xml").open("w", encoding="utf-8", newline="\n") as file:
        file.write(GAME_XML)

    copy_file(TABLES_XML, game_dir / "TABLES.xml")
    copy_tree_contents(TABLE_CORRECTIONS, game_dir / TABLE_CORRECTIONS.name)
    copy_file(TABLE_KEYS, game_dir / "KEYS.xml")
    copy_file(LOOSE_LAYOUT, game_dir / "LOOSE_LAYOUT.tsv")
    if STOCK_HASHES.is_file():
        copy_file(STOCK_HASHES, game_dir / "STOCK_HASHES.tsv")
    else:
        print("No data/STOCK_HASHES.tsv: the leaderboards' baseline is PATCH_DATA's files "
              "(sbx --write-stock-hashes makes it).")

    with (game_dir / "sbx.toml").open("w", encoding="utf-8", newline="\n") as file:
        file.write(RELEASE_SETTINGS)

    print("Wrote game.xml and sbx.toml (online_backend = eos), copied TABLES.xml, itc_corrections, KEYS.xml and "
          "LOOSE_LAYOUT.tsv.")


def copy_eos_config(build_dir: Path, game_dir: Path) -> None:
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

    copy_file(config, game_dir / "eos" / "config.ini")
    print("Copied eos/config.ini.")


def validate_inputs() -> None:
    """Check the build's files and the source assets."""
    required_paths = [
        BUILD / "sbx_pc.exe",
        BUILD / "sbx.exe",
        PATCH_DATA,
        ADDON_DATA,
        TABLES_XML,
        TABLE_CORRECTIONS,
        LOOSE_LAYOUT,
        LAUNCHER_TEXT,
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

    for name in ("sbx_pc.exe", "sbx.exe"):
        if not (BUILD / name).is_file():
            raise FileNotFoundError(f"Not a file: {BUILD / name}")

    for folder in (PATCH_DATA, ADDON_DATA):
        if not folder.is_dir():
            raise NotADirectoryError(folder)

    if not REMAP.is_dir():
        print(f"No {REMAP}: the release can't install from Import Tuner Challenge.")


# ------------------------------------------------------------
# Windows release package
# ------------------------------------------------------------

def package_windows() -> None:
    """Create the Windows release directory and ZIP."""
    print("\nPackaging Windows release...")

    remove_path(WIN_DIR)
    game_dir = WIN_DIR / GAME_FOLDER
    game_dir.mkdir(parents=True, exist_ok=True)

    # The launcher at the root (SDL is linked in).
    copy_file(BUILD / "sbx.exe", WIN_DIR / "sbx.exe")
    copy_tree_contents(LAUNCHER_TEXT, WIN_DIR / "LAUNCHER")

    # The engine with every DLL beside it, in the game folder.
    copy_file(BUILD / "sbx_pc.exe", game_dir / "sbx_pc.exe")

    dlls = sorted(BUILD.glob("*.dll"))

    for dll in dlls:
        copy_file(dll, game_dir / dll.name)

    print(f"Copied the launcher, the engine and {len(dlls)} DLL(s).")

    copy_eos_config(BUILD, game_dir)
    write_game_folder_files(game_dir)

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
        root = files[0].parent
        command = [
            wsl, "--cd", str(root), "-e",
            "strip", "--strip-debug",
            *[f.relative_to(root).as_posix() for f in files],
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

    if not (LINUX_BUILD / "sbx_pc").is_file():
        print(f"No Linux build at {LINUX_BUILD / 'sbx_pc'}: skipped.")
        print("build.bat builds it in WSL.")
        return False

    if not (LINUX_BUILD / "sbx").is_file():
        print(f"No launcher at {LINUX_BUILD / 'sbx'}: skipped.")
        return False

    remove_path(LINUX_DIR)
    game_dir = LINUX_DIR / GAME_FOLDER
    game_dir.mkdir(parents=True, exist_ok=True)

    # The launcher at the root; the engine and the shared libraries it loads
    # from its own folder ($ORIGIN) in the game folder.
    copy_file(LINUX_BUILD / "sbx", LINUX_DIR / "sbx")
    copy_tree_contents(LAUNCHER_TEXT, LINUX_DIR / "LAUNCHER")
    copy_file(LINUX_BUILD / "sbx_pc", game_dir / "sbx_pc")

    libraries = sorted(LINUX_BUILD.glob("*.so")) + sorted(LINUX_BUILD.glob("*.so.*"))

    for library in libraries:
        copy_file(library, game_dir / library.name)

    print(f"Copied the launcher, the engine and {len(libraries)} shared library(s).")

    copy_eos_config(LINUX_BUILD, game_dir)
    write_game_folder_files(game_dir)

    strip_debug_info(
        [LINUX_DIR / "sbx", game_dir / "sbx_pc"]
        + [game_dir / library.name for library in libraries]
    )

    remove_path(LINUX_TAR)

    executables = {"sbx", "sbx_pc"}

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
                item.name in executables or ".so" in item.suffixes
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

# Our content, where it goes in the game folder (unpacked over a release).
CONTENT = [
    (PATCH_DATA, f"{GAME_FOLDER}/PATCH_DATA"),
    (ADDON_DATA, f"{GAME_FOLDER}/ADDON_DATA"),
    (REMAP, f"{GAME_FOLDER}/ASSETS/REMAP"),
]


def add_assets_to_zip(
    archive: zipfile.ZipFile,
    source: Path,
    archive_folder: str,
) -> None:
    """Add the files under source to the ZIP under archive_folder."""
    for item in sorted(source.rglob("*")):
        if item.is_symlink():
            raise RuntimeError(
                f"Refusing to package symlink: {item}"
            )

        if not item.is_file():
            continue

        relative = item.relative_to(source).as_posix()

        archive.write(item, f"{archive_folder}/{relative}")


def package_assets() -> None:
    """Create the versioned assets ZIP, laid out to unpack over a release."""
    print("\nPackaging assets...")

    remove_path(ASSETS_ZIP)

    with zipfile.ZipFile(
        ASSETS_ZIP,
        mode="w",
        compression=zipfile.ZIP_DEFLATED,
        compresslevel=9,
    ) as archive:
        for source, folder in CONTENT:
            # REMAP holds the launcher's ITC install tables (itc_build_map.xml,
            # itc_image_map.tsv); without it only SBX discs install.
            if source.is_dir():
                add_assets_to_zip(archive, source, folder)

    print(f"Created: {ASSETS_ZIP}")


# ------------------------------------------------------------
# Test deployment
# ------------------------------------------------------------

def clean_test_directory() -> None:
    """
    Remove what a release puts in the test install, keeping its disc
    install: SBX/ASSETS (all but REMAP) and SBX/install.xml. Anything
    else (the old flat layout's assets/, for one) is left alone.
    """
    print("\nCleaning test deployment...")

    TEST_GAME.mkdir(parents=True, exist_ok=True)

    # SDL3rd.dll: an older release's (SDL is linked in now).
    for name in ("sbx.exe", "SDL3rd.dll", "LAUNCHER"):
        path = TEST_DIR / name
        if path.exists():
            print(f"Removing: {path}")
            remove_path(path)

    for item in TEST_GAME.iterdir():
        if item.name in ("ASSETS", "install.xml"):
            continue

        print(f"Removing: {item}")
        remove_path(item)

    remove_path(TEST_GAME / "ASSETS" / "REMAP")

    if (TEST_DIR / "assets").exists():
        print(
            f"Note: {TEST_DIR / 'assets'} is the old layout's game data; the "
            "launcher doesn't use it (install from a disc instead)."
        )


def deploy_test_build() -> None:
    """Deploy the Windows release and our content to release_test/sbx."""
    print("\nDeploying test build...")

    TEST_GAME.mkdir(parents=True, exist_ok=True)

    copy_file(WIN_DIR / "sbx.exe", TEST_DIR / "sbx.exe")
    copy_tree_contents(WIN_DIR / "LAUNCHER", TEST_DIR / "LAUNCHER")
    copy_tree_contents(WIN_DIR / GAME_FOLDER, TEST_GAME)

    # Copies, not links: the test install is what a player unpacks.
    for source, folder in CONTENT:
        if source.is_dir():
            copy_tree_contents(source, TEST_DIR / folder)

    if not (TEST_GAME / "install.xml").is_file():
        print("No disc install yet: open sbx.exe and install from a disc.")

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
    print(f"Launcher:      {TEST_DIR / 'sbx.exe'}")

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
