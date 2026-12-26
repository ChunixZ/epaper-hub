#!/usr/bin/env python3
"""Build a pinned CrossPoint baseline or the ePaper Hub X4 application image."""

import argparse
import base64
import json
from importlib.metadata import PackageNotFoundError, version
import os
from pathlib import Path
import shutil
import subprocess
import sys


CLIENT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(CLIENT_DIR.parents[1] / "tools"))
import firmware

BUILD_DIR = CLIENT_DIR / "build"
UPSTREAM = "https://github.com/crosspoint-reader/crosspoint-reader.git"
VERSION = "2.0.0"
REVISION = "42d58daaabcf469a2e5e1ba871714fb9dcf51d29"
PATCHES = sorted((CLIENT_DIR / "patches").glob("*.patch"))
PIO_CORE = "pioarduino==6.1.19"
PIO_ENV = "gh_release"


def git(checkout, *args):
    subprocess.run(["git", "-C", str(checkout), *args], check=True)


def prepare_checkout(checkout):
    if not checkout.exists():
        subprocess.run(
            ["git", "clone", "--depth", "1", "--branch", VERSION, UPSTREAM, str(checkout)],
            check=True,
        )
    actual = subprocess.check_output(["git", "-C", str(checkout), "rev-parse", "HEAD"], text=True).strip()
    if actual != REVISION:
        raise SystemExit(f"{checkout} is at {actual}, expected {REVISION}.")
    git(checkout, "reset", "--hard", REVISION)
    git(checkout, "clean", "-fd", "src/")
    git(checkout, "submodule", "update", "--init", "--recursive", "--depth", "1")


def integrate(checkout, release, display):
    # Reset tracked/untracked files under src/ so deleted Hub* sources or removed
    # patches never linger across builds.
    git(checkout, "apply", "--check", *(str(patch) for patch in PATCHES))
    git(checkout, "apply", *(str(patch) for patch in PATCHES))
    target = checkout / "src/activities/home"
    for stale in target.glob("Hub*"):
        if stale.is_file():
            stale.unlink()
    for source in sorted((CLIENT_DIR / "src").iterdir()):
        if source.is_file() and source.suffix in (".h", ".cpp"):
            shutil.copy2(source, target / source.name)
    # Pin the file names and CRCs in flash, even when downloading over LAN HTTP.
    catalog = json.loads((CLIENT_DIR.parents[1] / "gateway/internal/hub/x4fonts.json").read_text(encoding="utf-8"))
    catalog.pop("baseUrl")
    for family in catalog["families"]:
        for file in family["files"]:
            file.pop("sha256")
    (target / "HubFontCatalog.h").write_text(
        '#pragma once\ninline constexpr char hubFontCatalog[] = R"hub('
        + json.dumps(catalog, separators=(",", ":")) + ')hub";\n',
        encoding="utf-8",
    )
    pub_pem = (CLIENT_DIR / "ota-public-key.pem").read_text(encoding="utf-8")
    gw_pem = (CLIENT_DIR.parents[1] / "gateway/internal/hub/x4.pem").read_text(encoding="utf-8")
    if pub_pem.strip() != gw_pem.strip():
        raise SystemExit("clients/xteink-x4/ota-public-key.pem does not match gateway/internal/hub/x4.pem")
    pem_body = [
        line.strip()
        for line in pub_pem.splitlines()
        if line.strip() and not line.strip().startswith("-----")
    ]
    key = base64.b64decode("".join(pem_body), validate=True)
    (target / "HubOtaBuild.h").write_text(
        "#pragma once\n"
        f'#define HUB_FW_VERSION "{display}"\n'
        f"#define HUB_OTA_RELEASE {release}\n"
        f'#define HUB_OTA_RELEASE_TEXT "{release}"\n'
        "inline constexpr unsigned char HUB_OTA_PUBLIC_KEY[] = {" + ", ".join(hex(byte) for byte in key) + "};\n",
        encoding="utf-8",
    )


def configure_toolchain(checkout):
    core_dir = Path(os.environ.setdefault("PLATFORMIO_CORE_DIR", str(BUILD_DIR / "platformio"))).expanduser().resolve()
    os.environ["PLATFORMIO_CORE_DIR"] = str(core_dir)
    scripts = core_dir / "penv" / ("Scripts" if os.name == "nt" else "bin")
    suffix = ".exe" if os.name == "nt" else ""
    nested_python = scripts / f"python{suffix}"
    if not nested_python.is_file():
        subprocess.run([sys.executable, "-m", "platformio", "pkg", "install", "-e", PIO_ENV], cwd=checkout, check=True)
    installed = subprocess.run(
        [str(nested_python), "-c", "from importlib.metadata import version; print('pioarduino==' + version('pioarduino'))"],
        capture_output=True, text=True,
    )
    if installed.returncode or installed.stdout.strip() != PIO_CORE:
        # CrossPoint's custom SDK build invokes this second PlatformIO. The
        # pinned platform and newer cores otherwise replace each other's SCons.
        uv_bin = scripts / f"uv{suffix}"
        if uv_bin.is_file():
            subprocess.run([str(uv_bin), "pip", "install", "--python", str(nested_python), PIO_CORE], check=True)
        else:
            subprocess.run([str(nested_python), "-m", "pip", "install", PIO_CORE], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument("--baseline", action="store_true", help="build unmodified CrossPoint")
    target.add_argument("--release", type=int, help="monotonic ePaper Hub X4 OTA release number")
    target.add_argument("--current", action="store_true", help="build the latest allocated X4 version")
    parser.add_argument("-j", "--jobs", type=int, default=4)
    args = parser.parse_args()
    if args.current:
        args.release = firmware.current(firmware.X4)["release"]
    if not args.baseline and not 1 <= args.release <= 2147483647:
        parser.error("--release must be between 1 and 2147483647")
    if not (3, 10) <= sys.version_info[:2] <= (3, 14):
        sys.exit("The pinned CrossPoint platform needs Python 3.10–3.14.")
    try:
        installed = f"pioarduino=={version('pioarduino')}"
    except PackageNotFoundError:
        installed = ""
    if installed != PIO_CORE:
        sys.exit(f"Install CrossPoint's PlatformIO core in this Python environment: python -m pip install {PIO_CORE}")

    BUILD_DIR.mkdir(exist_ok=True)
    checkout = BUILD_DIR / ("upstream" if args.baseline else "integrated")
    prepare_checkout(checkout)
    if not args.baseline:
        display = firmware.current(firmware.X4, args.release)["version"]
        integrate(checkout, args.release, display)
    configure_toolchain(checkout)
    subprocess.run(
        [sys.executable, "-m", "platformio", "run", "-e", PIO_ENV, "-j", str(args.jobs)],
        cwd=checkout,
        check=True,
    )
    name = f"crosspoint-{VERSION}-x4-baseline.bin" if args.baseline else f"epaper-hub-x4-{display}.bin"
    artifact = BUILD_DIR / name
    source = checkout / ".pio" / "build" / PIO_ENV / "firmware.bin"
    if not args.baseline and artifact.exists() and source.read_bytes() != artifact.read_bytes():
        sys.exit(f"{artifact} already exists with different contents. Use a new release number.")
    shutil.copy2(source, artifact)
    print(f"Built {artifact}")


if __name__ == "__main__":
    main()
