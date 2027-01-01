#!/usr/bin/env python3
"""Build the compressed animal/house template bank used by offline editing.

The identity set and the two binary records per animal come from NHSE (GPL-3.0).
The pinned checkout is supplied explicitly so a build never silently consumes an
unrelated working copy.  Output entries are validated before they enter the NRO.
"""

from __future__ import annotations

import argparse
import pathlib
import struct
import subprocess
import zlib

MAGIC = b"AVT1"
ANIMAL_SIZE = 0x13230
HOUSE_SIZE = 0x12E8
ENTRY_INDEX_SIZE = 17
NHSE_COMMIT = "cb0745415945776f73375bf0a434a8babf059307"


def read_one(path: pathlib.Path, expected: int) -> bytes:
    data = path.read_bytes()
    if len(data) != expected:
        raise SystemExit(f"{path}: expected {expected:#x} bytes, got {len(data):#x}")
    return data


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--nhse", type=pathlib.Path, required=True)
    parser.add_argument("--output", type=pathlib.Path, required=True)
    args = parser.parse_args()

    actual = subprocess.check_output(
        ["git", "-C", str(args.nhse), "rev-parse", "HEAD"], text=True
    ).strip()
    if actual != NHSE_COMMIT:
        raise SystemExit(
            f"NHSE checkout must be {NHSE_COMMIT}, got {actual}"
        )

    villagers = args.nhse / "NHSE.Villagers/Resources/Villagers"
    houses = args.nhse / "NHSE.Villagers/Resources/Houses"
    animal_paths = {path.name[:-5]: path for path in villagers.glob("*V.bin")}
    house_paths = {path.name[:-5]: path for path in houses.glob("*H.bin")}
    if len(animal_paths) != 417 or animal_paths.keys() != house_paths.keys():
        raise SystemExit(
            "NHSE villager and house template sets must be identical and contain 417 ids"
        )

    ids = sorted(animal_paths)
    blobs: list[tuple[str, bytes, bytes]] = []
    for ident in ids:
        if len(ident) != 5 or not ident.isascii():
            raise SystemExit(f"unexpected internal villager id: {ident!r}")
        animal = read_one(animal_paths[ident], ANIMAL_SIZE)
        house = read_one(house_paths[ident], HOUSE_SIZE)
        blobs.append((ident, zlib.compress(animal, 9), zlib.compress(house, 9)))

    index_size = len(blobs) * ENTRY_INDEX_SIZE
    offset = len(MAGIC) + 4 + index_size
    index = bytearray()
    payload = bytearray()
    for ident, animal, house in blobs:
        index.extend(ident.encode("ascii"))
        index.extend(struct.pack("<HHII", len(animal), len(house), offset, offset + len(animal)))
        payload.extend(animal)
        payload.extend(house)
        offset += len(animal) + len(house)

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(MAGIC + struct.pack("<I", len(blobs)) + index + payload)
    print(
        f"wrote {len(blobs)} templates, {len(index) + len(payload) + 8:,} bytes, "
        f"source={args.nhse}"
    )


if __name__ == "__main__":
    main()
