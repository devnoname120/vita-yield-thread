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
PLUGIN_LIBRARY_NID = 0x27698507
PLUGIN_FUNCTION_NIDS = (
    0xA94EA885,
    0x51D4BE2A,
    0xF1A4E65A,
    0x658EE960,
    0x5C8AFB41,
    0x11E97999,
)
HARNESS_PLUGIN_FUNCTION_NIDS = (
    0xA94EA885,
    0xF1A4E65A,
    0x658EE960,
    0x5C8AFB41,
    0x11E97999,
)
VITA_STUB_TRAILER = 0xE320F000
VITA_IMPORT_WEAK = 0x8
FORBIDDEN_NETWORK_TEXT = (b"192.168.", b"ftp://", b"curl ", b"curl\t")
RUNTIME_SOURCE_PATHS = (
    "CMakeLists.txt",
    "main.c",
    "plugin_tests.c",
    "plugin_tests.h",
    "plugin_report.c",
    "plugin_report.h",
    "../device-harness/harness_core.c",
    "../device-harness/harness_core.h",
    "../plugin/vita_yield_thread_plugin.h",
)


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def require_file(path: Path, label: str) -> None:
    if not path.is_file():
        raise ValueError(f"{label} does not exist: {path}")


def validate_identity(value: str) -> str:
    if len(value) != 64 or any(character not in "0123456789abcdef" for character in value):
        raise ValueError("source identity is not a lowercase SHA-256 digest")
    return value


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
        if not label:
            raise ValueError("source identity label is empty")
        encoded = validate_identity(value).encode("ascii")
        if encoded not in elf_bytes:
            raise ValueError(f"ELF does not embed the current {label} source identity")


def verify_plugin_import_records(
    data: bytes,
    required_nids: tuple[int, ...] = PLUGIN_FUNCTION_NIDS,
) -> dict[str, object]:
    if not data:
        raise ValueError("plugin import container is empty")
    allowed = set(PLUGIN_FUNCTION_NIDS)
    required = set(required_nids)
    if not required or not required <= allowed:
        raise ValueError("invalid required plugin import set")
    found: dict[int, int] = {}
    unexpected: list[int] = []
    for offset in range(0, len(data) - 15):
        flags, library_nid, function_nid, trailer = struct.unpack_from("<IIII", data, offset)
        if library_nid != PLUGIN_LIBRARY_NID or trailer != VITA_STUB_TRAILER:
            continue
        if function_nid not in allowed:
            unexpected.append(function_nid)
            continue
        if function_nid in found:
            raise ValueError(f"duplicate plugin import NID 0x{function_nid:08x}")
        if not flags & VITA_IMPORT_WEAK:
            raise ValueError(f"strong plugin import NID 0x{function_nid:08x}")
        found[function_nid] = flags
    missing = required - set(found)
    if missing:
        rendered = ", ".join(f"0x{nid:08x}" for nid in sorted(missing))
        raise ValueError(f"missing plugin imports: {rendered}")
    if unexpected:
        rendered = ", ".join(f"0x{nid:08x}" for nid in sorted(set(unexpected)))
        raise ValueError(f"unexpected plugin imports: {rendered}")
    return {
        "library_nid": f"0x{PLUGIN_LIBRARY_NID:08x}",
        "weak_functions": len(found),
        "function_nids": [f"0x{nid:08x}" for nid in PLUGIN_FUNCTION_NIDS if nid in found],
    }


def verify_no_deployment_markers(data: bytes) -> None:
    lowered = data.lower()
    for marker in FORBIDDEN_NETWORK_TEXT:
        if marker in lowered:
            raise ValueError(f"deployment marker embedded in ELF: {marker.decode('ascii')!r}")


def verify_velf_plugin_import_descriptor(data: bytes) -> dict[str, object]:
    if not data:
        raise ValueError("VELF is empty")
    needle = struct.pack("<I", PLUGIN_LIBRARY_NID)
    candidates: list[tuple[int, int, int, int, int]] = []
    offset = data.find(needle)
    while offset >= 0:
        start = offset - 0x10
        if start >= 0 and start + 0x34 <= len(data):
            size, version, flags, function_count = struct.unpack_from("<HHHH", data, start)
            if size == 0x34 and version == 1:
                candidates.append((start, size, version, flags, function_count))
        offset = data.find(needle, offset + 1)
    if not candidates:
        raise ValueError("VELF plugin import descriptor is missing")
    if len(candidates) != 1:
        raise ValueError("VELF contains duplicate plugin import descriptors")
    start, size, version, flags, function_count = candidates[0]
    if not flags & VITA_IMPORT_WEAK:
        raise ValueError("strong VELF plugin import descriptor")
    expected_count = len(HARNESS_PLUGIN_FUNCTION_NIDS)
    if function_count != expected_count:
        raise ValueError(
            f"VELF plugin import function count is {function_count}, expected {expected_count}"
        )
    return {
        "offset": start,
        "size": size,
        "version": version,
        "flags": f"0x{flags:04x}",
        "function_count": function_count,
        "library_nid": f"0x{PLUGIN_LIBRARY_NID:08x}",
    }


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
        raise ValueError(f"unsafe VPK entry path: {name}")


def inspect_vpk(path: Path, expected_self: bytes) -> dict[str, object]:
    with zipfile.ZipFile(path, "r") as archive:
        names = [entry.filename for entry in archive.infolist()]
        if len(names) != len(set(names)):
            raise ValueError("VPK contains duplicate entries")
        for name in names:
            _validate_name(name)
        if set(names) != EXPECTED_ENTRIES:
            raise ValueError(f"unexpected VPK entries: {sorted(names)}")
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


def build_manifest(args: argparse.Namespace) -> dict[str, object]:
    for path, label in (
        (args.vpk, "VPK"),
        (args.self_file, "SELF"),
        (args.elf, "ELF"),
        (args.velf, "VELF"),
        (args.plugin_stub, "plugin import stub"),
    ):
        require_file(path, label)
    plugin_identity = validate_identity(args.plugin_source_identity)
    self_bytes = args.self_file.read_bytes()
    elf_bytes = args.elf.read_bytes()
    velf_bytes = args.velf.read_bytes()
    verify_no_deployment_markers(elf_bytes)
    stub_imports = verify_plugin_import_records(args.plugin_stub.read_bytes())
    elf_imports = verify_plugin_import_records(elf_bytes, HARNESS_PLUGIN_FUNCTION_NIDS)
    velf_import = verify_velf_plugin_import_descriptor(velf_bytes)
    package = inspect_vpk(args.vpk, self_bytes)
    harness_identity, source_hashes = harness_source_identity(args.harness_dir)
    verify_embedded_identities(elf_bytes, {
        "plugin": plugin_identity,
        "harness": harness_identity,
    })
    expected = {
        "TITLE_ID": args.title_id,
        "TITLE": args.name,
        "APP_VER": args.version,
    }
    observed = {key: package["sfo"].get(key) for key in expected}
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
            "velf": {"path": str(args.velf), "size": args.velf.stat().st_size, "sha256": sha256_file(args.velf)},
            "plugin_stub": {"path": str(args.plugin_stub), "size": args.plugin_stub.stat().st_size, "sha256": sha256_file(args.plugin_stub)},
        },
        "sources": {
            "plugin_sha256": plugin_identity,
            "harness_sha256": harness_identity,
            "files": source_hashes,
        },
        "plugin_imports": {
            "archive": stub_imports,
            "elf": elf_imports,
            "velf": velf_import,
            "resolution": "WEAK_DEFERRED_UNTIL_TITLE_PLUGIN_EXPORT_REGISTRATION",
        },
        "deployment_markers": "ABSENT",
        "deployment": "NOT_PERFORMED",
    }


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Validate the local Vita yield plugin harness VPK")
    parser.add_argument("--vpk", type=Path, required=True)
    parser.add_argument("--self", dest="self_file", type=Path, required=True)
    parser.add_argument("--elf", type=Path, required=True)
    parser.add_argument("--velf", type=Path, required=True)
    parser.add_argument("--plugin-stub", type=Path, required=True)
    parser.add_argument("--plugin-source-identity", required=True)
    parser.add_argument("--harness-dir", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--title-id", default="VYRP00001")
    parser.add_argument("--name", default="Vita Yield Plugin Test")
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
