#!/usr/bin/env python3
import hashlib
import struct
import tempfile
import unittest
import warnings
import zipfile
from pathlib import Path

import verify_package


def make_sfo(values: dict[str, str]) -> bytes:
    keys = bytearray()
    data = bytearray()
    entries = []
    for key, value in values.items():
        key_offset = len(keys)
        keys.extend(key.encode("ascii") + b"\0")
        encoded = value.encode("utf-8") + b"\0"
        data_offset = len(data)
        data.extend(encoded)
        while len(data) % 4:
            data.append(0)
        entries.append((key_offset, 0x0204, len(encoded), len(encoded), data_offset))
    key_table = 20 + 16 * len(entries)
    data_table = key_table + len(keys)
    header = struct.pack("<4sIIII", b"\0PSF", 0x101, key_table, data_table, len(entries))
    table = b"".join(struct.pack("<HHIII", *entry) for entry in entries)
    return header + table + bytes(keys) + bytes(data)


def make_vpk(path: Path, names: list[tuple[str, bytes]]) -> None:
    with warnings.catch_warnings():
        warnings.simplefilter("ignore", UserWarning)
        with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            for name, data in names:
                archive.writestr(name, data)


class VerifyPackageTests(unittest.TestCase):
    def test_embedded_identity_check(self):
        relay = "a" * 64
        harness = "b" * 64
        verify_package.verify_embedded_identities(
            f"prefix-{relay}-{harness}-suffix".encode(),
            {"relay": relay, "harness": harness},
        )
        with self.assertRaises(ValueError):
            verify_package.verify_embedded_identities(
                harness.encode(),
                {"relay": relay, "harness": harness},
            )
        with self.assertRaises(ValueError):
            verify_package.verify_embedded_identities(
                b"not-a-hash",
                {"relay": "not-a-hash"},
            )

    def test_harness_source_identity_uses_declared_order(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary) / "device-harness"
            root.mkdir()
            expected_material = bytearray()
            for relative in verify_package.RUNTIME_SOURCE_PATHS:
                path = (root / relative).resolve()
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(relative, encoding="utf-8")
                value = hashlib.sha256(relative.encode("utf-8")).hexdigest()
                expected_material.extend(value.encode("ascii") + b"|")
            identity, hashes = verify_package.harness_source_identity(root)
            self.assertEqual(identity, hashlib.sha256(expected_material).hexdigest())
            self.assertEqual(list(hashes), list(verify_package.RUNTIME_SOURCE_PATHS))

    def test_parse_sfo_strings(self):
        sfo = make_sfo({
            "TITLE_ID": "VYRL00001",
            "TITLE": "Vita Yield Relay Test",
            "APP_VER": "01.00",
        })
        parsed = verify_package.parse_sfo(sfo)
        self.assertEqual(parsed["TITLE_ID"], "VYRL00001")
        self.assertEqual(parsed["TITLE"], "Vita Yield Relay Test")
        self.assertEqual(parsed["APP_VER"], "01.00")

    def test_valid_archive(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self_bytes = b"SELF"
            sfo = make_sfo({
                "TITLE_ID": "VYRL00001",
                "TITLE": "Vita Yield Relay Test",
                "APP_VER": "01.00",
            })
            vpk = root / "test.vpk"
            make_vpk(vpk, [("sce_sys/param.sfo", sfo), ("eboot.bin", self_bytes)])
            result = verify_package.inspect_vpk(vpk, self_bytes)
            self.assertEqual(result["entries"], ["eboot.bin", "sce_sys/param.sfo"])
            self.assertEqual(result["sfo"]["TITLE_ID"], "VYRL00001")

    def test_rejects_traversal_duplicate_missing_and_mismatched_eboot(self):
        sfo = make_sfo({"TITLE_ID": "VYRL00001", "TITLE": "Vita Yield Relay Test", "APP_VER": "01.00"})
        cases = [
            [("../escape", b"x"), ("sce_sys/param.sfo", sfo), ("eboot.bin", b"SELF")],
            [("sce_sys/param.sfo", sfo), ("eboot.bin", b"SELF"), ("eboot.bin", b"SELF")],
            [("sce_sys/param.sfo", sfo)],
            [("sce_sys/param.sfo", sfo), ("eboot.bin", b"OTHER")],
        ]
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            for index, entries in enumerate(cases):
                vpk = root / f"bad-{index}.vpk"
                make_vpk(vpk, entries)
                with self.assertRaises(ValueError):
                    verify_package.inspect_vpk(vpk, b"SELF")

    def test_rejects_bad_sfo_bounds(self):
        with self.assertRaises(ValueError):
            verify_package.parse_sfo(b"\0PSF" + b"\0" * 16)


if __name__ == "__main__":
    unittest.main()
