#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Tests de tools/compare_e1.py (sans ebusd ni v5).
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import compare_e1 as c  # noqa: E402


def snap(ts, uptime, seen, grab, errors=0, log=(), log_first="2026-12-10 00:00:00"):
    return {"ts": ts,
            "v5": {"status": {"uptime": uptime, "ebus": {"signal": True}},
                   "seen": {"entries": seen, "overflow": 0},
                   "metrics": {"fw": {"errors": errors, "queue_dropped": 0, "heap_min": 1}}},
            "box": {"grab": grab, "info": "signal: acquired\n", "bus_log": list(log),
                    "log_first": log_first}}


class Compare(unittest.TestCase):
    def test_parse_grab(self):
        g = c.parse_grab("3108070400 / 0ab5 = 5\n3108b5090127 / 094e = 56: decoded\nbruit\n")
        self.assertEqual(g, [{"master": "3108070400", "slave": "0ab5", "count": 5},
                             {"master": "3108b5090127", "slave": "094e", "count": 56}])

    def test_deltas_by_group_and_data(self):
        a = snap("2026-12-10 10:00:00", 100,
                 [{"master": "3108b509030d0500", "slave": "0201ff", "count": 10}],
                 [{"master": "3108b509030d0500", "slave": "0201ff", "count": 40},
                  {"master": "3108b509030d0600", "slave": "0101", "count": 3}])
        b = snap("2026-12-10 11:00:00", 3700,
                 [{"master": "3108b509030d0500", "slave": "0201ff", "count": 15},
                  {"master": "1008b5100900007433ffff01ff00", "slave": "00", "count": 2}],
                 [{"master": "3108b509030d0500", "slave": "0201ff", "count": 44},
                  {"master": "3108b509030d0600", "slave": "0102", "count": 4},
                  {"master": "1008b5100900007433ffff01ff00", "slave": "00", "count": 2}],
                 errors=1, log=["2026-12-10 09:59:59", "2026-12-10 10:30:00"])
        rep = c.compare(a, b)
        rows = {r["group"]: r for r in rep["groups"]}
        self.assertEqual(rows["3108b509"], {"group": "3108b509", "v5": 5, "box": 5, "diff": 0})
        self.assertEqual(rows["1008b510"]["diff"], 0)
        self.assertEqual(rep["data_same"], 2)
        self.assertEqual(rep["data_differ"], 0)
        self.assertEqual(rep["v5_errors"], 1)
        self.assertEqual(rep["box_bus_log_lines"], 1)

    def test_reboot_and_unreachable(self):
        a = snap("2026-12-10 10:00:00", 5000, [{"master": "3108070400", "slave": "", "count": 9}], [])
        b = snap("2026-12-10 11:00:00", 60, [{"master": "3108070400", "slave": "", "count": 2}], [])
        rep = c.compare(a, b)
        self.assertTrue(rep["v5_rebooted"])
        self.assertEqual(rep["groups"][0]["v5"], 2)
        b["v5"]["seen"] = {"error": "timeout"}
        self.assertIn("error", c.compare(a, b))

    def test_box_restart_and_truncated_log(self):
        a = snap("2026-12-10 10:00:00", 100, [], [{"master": "3108070400", "slave": "", "count": 50}])
        b = snap("2026-12-10 11:00:00", 3700, [], [{"master": "3108070400", "slave": "", "count": 3}],
                 log_first="2026-12-10 10:20:00")
        rep = c.compare(a, b)
        self.assertTrue(rep["box_restarted"])
        self.assertEqual(rep["groups"][0]["box"], 3)
        self.assertTrue(rep["box_log_partial"])
        self.assertNotIn("box_log_partial", c.compare(a, snap("2026-12-10 11:00:00", 3700, [], [])))

    def test_only_passive_ebusctl(self):
        with self.assertRaises(SystemExit):
            c.ebusctl("read", "Status01")
        with self.assertRaises(SystemExit):
            c.ebusctl("hex", "08070400")


if __name__ == "__main__":
    unittest.main()
