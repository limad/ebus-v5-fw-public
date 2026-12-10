#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Tests de tools/ebusd2bundle.py sur l'extrait reel de la box (test/data/).
#   python3 -I tools/test_ebusd2bundle.py
import copy
import json
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ebusd2bundle as b  # noqa: E402

DATA = os.path.join(HERE, "..", "test", "data")
CONFIG = os.path.join(DATA, "config")


def load():
    with open(os.path.join(DATA, "dumpconfig_extrait.json")) as fh:
        dump = json.load(fh)
    with open(os.path.join(DATA, "ebusctl_info.txt")) as fh:
        info = fh.read()
    return dump, info


class Info(unittest.TestCase):
    def test_parse_info(self):
        _, info = load()
        loaded, scanned = b.parse_info(info)
        self.assertEqual(loaded[0x08], ["vaillant/bai.0010021901.inc", "vaillant/08.bai.csv"])
        self.assertEqual(loaded[0x15], ["vaillant/15.scc.csv"])
        self.assertEqual(scanned[0x08]["SW"], "0609")
        self.assertNotIn(0x10, loaded)  # maitre sans fichier

    def test_unconditional_includes_only(self):
        files = b.follow_includes(["vaillant/08.bai.csv"], CONFIG)
        self.assertIn("vaillant/local.bai.inc", files)
        self.assertIn("vaillant/local.Ordres.inc", files)
        # inclusion conditionnelle : choisie par ebusd (ebusctl info), pas ici
        self.assertNotIn("vaillant/bai.0010021901.inc", files)

    def test_missing_loaded_file_refused(self):
        with self.assertRaises(b.BundleError):
            b.follow_includes(["vaillant/absent.csv"], CONFIG)


class Build(unittest.TestCase):
    def setUp(self):
        self.dump, self.info = load()

    def test_keeps_loaded_files_drops_other_variants(self):
        bundle, _, _ = b.build(self.dump, self.info, CONFIG)
        names = {(m[0], m[1], m[2]) for m in bundle["msgs"]}
        self.assertIn(("bai", "DateTime", 0), names)   # 08.bai.csv
        self.assertIn(("bai", "Status01", 0), names)   # local.bai.inc
        # « uw » : ecriture (1) + passif (2), local.Ordres.inc
        self.assertIn(("Ordres", "SetMode", 3), names)
        # variantes d'autres materiels (bai.0010002315.inc...) ecartees
        self.assertNotIn(("bai", "FlowTemp", 0), names)
        self.assertNotIn(("bai", "Faultlist", 0), names)
        self.assertEqual(len(bundle["msgs"]), 3)

    def test_setmode_fields(self):
        bundle, _, _ = b.build(self.dump, self.info, CONFIG)
        sm = [m for m in bundle["msgs"] if m[1] == "SetMode"][0]
        self.assertEqual(sm[3], 0x08)
        self.assertEqual(sm[4], "b51000")
        types = [f[2] for f in sm[5]]
        self.assertEqual(types, ["UCH", "D1C", "D1C", "UCH", "IGN", "BI0", "BI1", "BI2",
                                 "IGN", "BI0", "BI1", "BI2"])
        self.assertEqual(sm[5][0][5], {"0": "auto", "1": "off", "2": "water"})
        self.assertTrue(all(f[1] == 0 for f in sm[5]))  # cote maitre

    def test_sha256_and_verify(self):
        bundle, out, _ = b.build(self.dump, self.info, CONFIG)
        self.assertTrue(b.verify(json.loads(out)))
        bad = copy.deepcopy(bundle)
        bad["msgs"][0][1] = "Autre"
        with self.assertRaises(b.BundleError):
            b.verify(bad)

    def test_deterministic(self):
        _, out1, _ = b.build(self.dump, self.info, CONFIG)
        _, out2, _ = b.build(copy.deepcopy(self.dump), self.info, CONFIG)
        self.assertEqual(out1, out2)

    def test_exact_duplicates_merged(self):
        dump = copy.deepcopy(self.dump)
        dump["messages"] += [m for m in dump["messages"] if m["name"] == "SetMode"]
        bundle, _, _ = b.build(dump, self.info, CONFIG)
        self.assertEqual(len(bundle["msgs"]), 3)

    def test_unknown_type_refused(self):
        dump = copy.deepcopy(self.dump)
        for m in dump["messages"]:
            if m["name"] == "Status01":
                m["fielddefs"][0]["type"] = "TEM_P"
        with self.assertRaises(b.BundleError):
            b.build(dump, self.info, CONFIG)

    def test_limits(self):
        saved = dict(b.LIMITS)
        try:
            b.LIMITS["max_bytes"] = 200
            with self.assertRaises(b.BundleError):
                b.build(self.dump, self.info, CONFIG)
            b.LIMITS.update(saved)
            b.LIMITS["max_fields"] = 4
            with self.assertRaises(b.BundleError):
                b.build(self.dump, self.info, CONFIG)
        finally:
            b.LIMITS.clear()
            b.LIMITS.update(saved)

    def test_no_loaded_file_refused(self):
        with self.assertRaises(b.BundleError):
            b.build(self.dump, "version: ebusd 26.1\n", CONFIG)


class Conditions(unittest.TestCase):
    SCAN = {0x15: {"MF": "Vaillant", "SW": "0609", "HW": "3302"}}

    def cond(self, value, field="SW"):
        return {"name": "id_sw", "circuit": "scan", "zz": 0x15, "field": field, "value": value}

    def test_ranges(self):
        self.assertTrue(b.condition_holds(self.cond([141, 4294967295]), self.SCAN))
        self.assertFalse(b.condition_holds(self.cond([0, 140]), self.SCAN))

    def test_unknown_is_none(self):
        self.assertIsNone(b.condition_holds(self.cond([0, 1], field="XX"), self.SCAN))
        self.assertIsNone(b.condition_holds({"circuit": "bai", "zz": 8}, self.SCAN))

    def test_list_is_and(self):
        c = [self.cond([141, 999]), self.cond([0, 100])]
        self.assertFalse(b.condition_holds(c, self.SCAN))


class Ids(unittest.TestCase):
    def test_format_id(self):
        self.assertEqual(b.format_id([0xb5, 0x10, 0x00]), "b51000")
        self.assertEqual(b.format_id([[0xb5, 0x09, 0x0d], [0xb5, 0x09, 0x0e]]), "b5090d;b5090e")


class Binary(unittest.TestCase):
    def setUp(self):
        dump, info = load()
        self.bundle, _, _ = b.build(dump, info, CONFIG)

    def test_round_trip(self):
        data = b.to_binary(self.bundle, created=1796860000)
        msgs, meta, created = b.read_binary(data)
        self.assertEqual(created, 1796860000)
        self.assertEqual(meta["sha256_json"], self.bundle["sha256"])
        want = []
        for m in self.bundle["msgs"]:
            if m[2] & 4:
                continue
            fields = [[f[0], f[1], f[2],
                       0 if f[2] in b.NUMERIC or (f[2].startswith("BI") and f[3] == 1) else f[3],
                       f[4], f[5], f[6]] for f in m[5]]
            want.append([m[0], m[1], m[2], m[3], m[4], fields])
        key = lambda m: (m[0], m[1], m[4], m[2])
        self.assertEqual(sorted(msgs, key=key), sorted(want, key=key))

    def test_deterministic(self):
        self.assertEqual(b.to_binary(self.bundle, 1), b.to_binary(self.bundle, 1))

    def test_corruption_detected(self):
        data = bytearray(b.to_binary(self.bundle, 1))
        data[-5] ^= 1
        with self.assertRaises(b.BundleError):
            b.read_binary(bytes(data))

    def test_long_id_refused(self):
        bad = copy.deepcopy(self.bundle)
        bad["msgs"][0][4] = "b5" * 11  # 11 octets > 10
        with self.assertRaises(b.BundleError):
            b.to_binary(bad)


if __name__ == "__main__":
    unittest.main()
