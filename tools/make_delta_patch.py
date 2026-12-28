#!/usr/bin/env python3
"""Create a compressed delta OTA patch for the esp_delta_ota component."""

import argparse
import contextlib
import hashlib
import io
import re
import tempfile
from pathlib import Path

import detools
import esptool

PATCH_HEADER_SIZE = 64
PATCH_MAGIC = 0xFCCDDE10
BASE_DIGEST_SIZE = 32


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as file:
        for chunk in iter(lambda: file.read(65536), b""):
            digest.update(chunk)
    return digest.hexdigest()


def image_validation_hash(binary: Path, chip: str) -> bytes:
    """Return the app image hash checked by esp_partition_get_sha256()."""
    output = io.StringIO()
    with contextlib.redirect_stdout(output):
        esptool.main(["--chip", chip, "image_info", str(binary)])

    match = re.search(
        r"Validation hash:\s*([0-9a-fA-F]+)\s+\(valid\)", output.getvalue()
    )
    if match is None:
        raise RuntimeError(
            f"cannot find a valid image validation hash in {binary}; "
            "is it a complete ESP app image?"
        )
    digest = bytes.fromhex(match.group(1))
    if len(digest) != BASE_DIGEST_SIZE:
        raise RuntimeError(
            f"unexpected validation hash size {len(digest)} in {binary}"
        )
    return digest


def create_patch(chip: str, base_binary: Path, new_binary: Path, patch_file: Path) -> None:
    base_hash = image_validation_hash(base_binary, chip)

    with tempfile.TemporaryDirectory() as temp_dir:
        patch_body = Path(temp_dir) / "patch.bin"
        with base_binary.open("rb") as base, new_binary.open("rb") as new, patch_body.open(
            "wb"
        ) as patch:
            detools.create_patch(base, new, patch, compression="heatshrink")

        header = (
            PATCH_MAGIC.to_bytes(4, "little")
            + base_hash
            + bytes(PATCH_HEADER_SIZE - 4 - BASE_DIGEST_SIZE)
        )
        patch_file.parent.mkdir(parents=True, exist_ok=True)
        with patch_file.open("wb") as output, patch_body.open("rb") as body:
            output.write(header)
            output.write(body.read())

        applied = Path(temp_dir) / "applied.bin"
        detools.apply_patch_filenames(str(base_binary), str(patch_body), str(applied))
        if sha256_file(applied) != sha256_file(new_binary):
            patch_file.unlink(missing_ok=True)
            raise RuntimeError("generated delta patch does not reproduce new binary")

    print(
        f"delta patch: {base_binary.name} -> {new_binary.name}: "
        f"{patch_file} ({patch_file.stat().st_size} bytes)"
    )


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--chip", default="esp32s3", help="target chip (default: esp32s3)")
    parser.add_argument("--base-binary", required=True, type=Path)
    parser.add_argument("--new-binary", required=True, type=Path)
    parser.add_argument("--patch-file", required=True, type=Path)
    args = parser.parse_args()

    if not args.base_binary.is_file():
        parser.error(f"base binary not found: {args.base_binary}")
    if not args.new_binary.is_file():
        parser.error(f"new binary not found: {args.new_binary}")

    create_patch(args.chip, args.base_binary, args.new_binary, args.patch_file)


if __name__ == "__main__":
    main()
