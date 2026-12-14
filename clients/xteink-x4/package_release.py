#!/usr/bin/env python3
"""Prepare a signed ePaper Hub X4 release for the Pi gateway."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile


CLIENT_DIR = Path(__file__).resolve().parent
CHANNEL = "epaper-hub/xteink-x4/v1"
RELEASE_MARKER = re.compile(rb"EPAPERHUB-X4-OTA-V1:([1-9][0-9]{0,9});")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--signing-key", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()

    image = args.image.read_bytes()
    if (not 65536 <= len(image) <= 0x640000 or image[0] != 0xE9 or image[12:14] != b"\x05\x00"
            or image[23] != 1 or hashlib.sha256(image[:-32]).digest() != image[-32:]
            or b"CROSSPOINT-BOARD-V1:x4;" not in image):
        parser.error("expected a valid ESP32-C3 X4 application image")
    releases = set(RELEASE_MARKER.findall(image))
    if len(releases) != 1:
        parser.error("image must contain one ePaper Hub X4 release number")
    release = int(releases.pop())
    if release > 2147483647:
        parser.error("invalid release number in image")
    versions = re.findall(rb"EPAPERHUB-FW-V1:xteink-x4:(v[0-9]+\.[0-9]+\.[0-9]+);", image)
    if release >= 4 and len(versions) != 1:
        parser.error("missing or ambiguous firmware version")
    sha256 = hashlib.sha256(image).hexdigest()
    payload = f"{CHANNEL}\n{release}\n{len(image)}\n{sha256}\n".encode("ascii")
    with tempfile.TemporaryDirectory() as directory:
        signature = Path(directory) / "signature.der"
        subprocess.run(["openssl", "dgst", "-sha256", "-sign", str(args.signing_key), "-out", str(signature)],
                       input=payload, check=True)
        subprocess.run(["openssl", "dgst", "-sha256", "-verify", str(CLIENT_DIR / "ota-public-key.pem"),
                        "-signature", str(signature)], input=payload, check=True)
        manifest = {
            "channel": CHANNEL,
            "release": release,
            "size": len(image),
            "sha256": sha256,
            "signature": signature.read_bytes().hex(),
        }

    if versions:
        manifest["version"] = versions[0].decode("ascii")

    args.output.mkdir(parents=True, exist_ok=True)
    image_path = args.output / f"{sha256}.bin"
    manifest_path = args.output / "latest.json"
    image_path.write_bytes(image)
    with tempfile.NamedTemporaryFile(mode="w", dir=args.output, encoding="utf-8", delete=False) as pending:
        json.dump(manifest, pending, separators=(",", ":"))
        pending.write("\n")
    Path(pending.name).replace(manifest_path)
    print(f"Packaged X4 release {release} in {args.output}")


if __name__ == "__main__":
    main()
