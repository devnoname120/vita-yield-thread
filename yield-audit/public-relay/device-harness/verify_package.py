#!/usr/bin/env python3
from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
import zipfile
from pathlib import Path, PurePosixPath

EXPECTED_ENTRIES = {"eboot.bin", "sce_sys/param.sfo"}
RUNTIME_SOURCE_PATHS = (
    "CMakeLists.txt",
    "main.c",
    "vita_tests.c",
    "vita_tests.h",
    "device_report.c",
    "device_report.h",
    "harness_core.c",
    "harness_core.h",
    "../vita_yield_relay.c",
    "../vita_yield_relay.h",
)


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def harness_source_identity(root: Path) -> tuple[str, dict[str, str]]:
    hashes: dict[str, str] = {}
    material = bytearray()
    for relative in RUNTIME_SOURCE_PATHS:
        path = (root / relative).resolve()
        require_file(path, f"harness source {relative}")
        value = sha256_file(path)
        hashes[relative] = value
        material.extend(value.encode("ascii") + b"|")
    return sha256_bytes(bytes(material)), hashes


def verify_embedded_identities(elf_bytes: bytes, identities: dict[str, str]) -> None:
    if not elf_bytes:
        raise ValueError("ELF is empty")
    for label, value in identities.items():
        if not label or not value:
            raise ValueError("Embedded source identity is empty")
        if len(value) != 64 or any(character not in "0123456789abcdef" for character in value):
            raise ValueError(f"{label} source identity is not a lowercase SHA-256 digest")
        try:
            encoded = value.encode("ascii")
        except UnicodeEncodeError as error:
            raise ValueError(f"{label} source identity is not ASCII") from error
        if encoded not in elf_bytes:
            raise ValueError(f"ELF does not embed the current {label} source identity")


def parse_sfo(data: bytes) -> dict[str, object]:
    if len(data) < 20:
        raise ValueError("SFO header is truncated")
    magic, version, key_table, data_table, count = struct.unpack_from("<4sIIII", data)
    if magic != b"\0PSF":
        raise ValueError("SFO magic is invalid")
    table_end = 20 + count * 16
    if count > 1024 or table_end > len(data):
        raise ValueError("SFO entry table is invalid")
    if not table_end <= key_table <= data_table <= len(data):
        raise ValueError("SFO table offsets are invalid")
    values: dict[str, object] = {}
    for index in range(count):
        entry = 20 + index * 16
        key_offset, value_format, value_length, maximum_length, value_offset = struct.unpack_from(
            "<HHIII", data, entry
        )
        key_start = key_table + key_offset
        if key_start < key_table or key_start >= data_table:
            raise ValueError("SFO key offset is invalid")
        key_end = data.find(b"\0", key_start, data_table)
        if key_end < 0:
            raise ValueError("SFO key is unterminated")
        key = data[key_start:key_end].decode("ascii")
        if not key or key in values:
            raise ValueError("SFO key is empty or duplicated")
        value_start = data_table + value_offset
        value_end = value_start + value_length
        maximum_end = value_start + maximum_length
        if value_start < data_table or value_end < value_start or maximum_end < value_start:
            raise ValueError("SFO value offset overflows")
        if value_end > len(data) or maximum_end > len(data) or value_length > maximum_length:
            raise ValueError("SFO value is out of bounds")
        raw = data[value_start:value_end]
        if value_format == 0x0404:
            if value_length != 4:
                raise ValueError("SFO integer has an invalid size")
            values[key] = struct.unpack("<I", raw)[0]
        elif value_format in (0x0004, 0x0204):
            values[key] = raw.split(b"\0", 1)[0].decode("utf-8")
        else:
            values[key] = raw.hex()
    values["_version"] = version
    return values


def _validate_name(name: str) -> None:
    if not name or "\\" in name:
        raise ValueError("VPK entry name is invalid")
    path = PurePosixPath(name)
    if path.is_absolute() or any(part in ("", ".", "..") for part in path.parts):
        raise ValueError(f"Unsafe VPK entry path: {name}")


def inspect_vpk(path: Path, expected_self: bytes) -> dict[str, object]:
    with zipfile.ZipFile(path, "r") as archive:
        names = [entry.filename for entry in archive.infolist()]
        if len(names) != len(set(names)):
            raise ValueError("VPK contains duplicate entries")
        for name in names:
            _validate_name(name)
        if set(names) != EXPECTED_ENTRIES:
            raise ValueError(f"Unexpected VPK entries: {sorted(names)}")
        eboot = archive.read("eboot.bin")
        if eboot != expected_self:
            raise ValueError("VPK eboot.bin does not match the built SELF")
        sfo_data = archive.read("sce_sys/param.sfo")
    return {
        "entries": sorted(names),
        "eboot_sha256": sha256_bytes(eboot),
        "sfo_sha256": sha256_bytes(sfo_data),
        "sfo": parse_sfo(sfo_data),
    }


def require_file(path: Path, label: str) -> None:
    if not path.is_file():
        raise ValueError(f"{label} does not exist: {path}")


def build_manifest(args: argparse.Namespace) -> dict[str, object]:
    for path, label in (
        (args.vpk, "VPK"),
        (args.self_file, "SELF"),
        (args.elf, "ELF"),
        (args.relay_source, "relay source"),
    ):
        require_file(path, label)
    self_bytes = args.self_file.read_bytes()
    elf_bytes = args.elf.read_bytes()
    package = inspect_vpk(args.vpk, self_bytes)
    harness_hash, source_hashes = harness_source_identity(args.harness_dir)
    relay_hash = sha256_file(args.relay_source)
    verify_embedded_identities(elf_bytes, {
        "relay": relay_hash,
        "harness": harness_hash,
    })
    sfo = package["sfo"]
    expected = {
        "TITLE_ID": args.title_id,
        "TITLE": args.name,
        "APP_VER": args.version,
    }
    observed = {key: sfo.get(key) for key in expected}
    if observed != expected:
        raise ValueError(f"SFO metadata mismatch: expected {expected}, observed {observed}")
    return {
        "schema": 1,
        "status": "PASS",
        "expected": expected,
        "package": package,
        "artifacts": {
            "vpk": {"path": str(args.vpk), "size": args.vpk.stat().st_size, "sha256": sha256_file(args.vpk)},
            "self": {"path": str(args.self_file), "size": args.self_file.stat().st_size, "sha256": sha256_file(args.self_file)},
            "elf": {"path": str(args.elf), "size": args.elf.stat().st_size, "sha256": sha256_file(args.elf)},
            "relay_source": {
                "path": str(args.relay_source),
                "size": args.relay_source.stat().st_size,
                "sha256": relay_hash,
            },
        },
        "sources": {
            "harness_sha256": harness_hash,
            "files": source_hashes,
        },
        "deployment": "NOT_PERFORMED",
    }


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Validate the locally built Vita yield relay test VPK")
    parser.add_argument("--vpk", type=Path, required=True)
    parser.add_argument("--self", dest="self_file", type=Path, required=True)
    parser.add_argument("--elf", type=Path, required=True)
    parser.add_argument("--relay-source", type=Path, required=True)
    parser.add_argument("--harness-dir", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--title-id", default="VYRL00001")
    parser.add_argument("--name", default="Vita Yield Relay Test")
    parser.add_argument("--version", default="01.00")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    try:
        manifest = build_manifest(args)
    except (OSError, ValueError, zipfile.BadZipFile, UnicodeDecodeError) as error:
        print(f"verification failed: {error}", file=sys.stderr)
        return 1
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(manifest, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
