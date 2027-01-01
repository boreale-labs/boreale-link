#!/usr/bin/env python3
"""tools/ci_summary.py. python3 tools/test_ci_summary.py

Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
"""
import pathlib
import tempfile
import unittest

import ci_summary as cs


class Summaries(unittest.TestCase):
    def test_host_tests(self):
        self.assertIn("✅ Host tests, gcc: all passed", cs.host_tests("", "gcc", True, 3))
        failed = cs.host_tests("cc -o x\ntests/a/test.c:4: check failed: 1 == 2\n", "gcc", False, 3)
        self.assertIn("❌", failed)
        self.assertIn("- `tests/a/test.c:4: check failed: 1 == 2`", failed)
        self.assertIn("- `Segmentation fault`", cs.host_tests("Segmentation fault\n", "gcc", False, 3))

    def test_host_agent(self):
        with tempfile.TemporaryDirectory() as d:
            d = pathlib.Path(d)
            (d / "good.log").write_text("ok   one\nok   two\n")
            (d / "good.status").write_text("0 3\n")
            self.assertIn("✅ Host agent: all passed", cs.host_agent(cs.smoke_suites(d)))
            (d / "bad.log").write_text("ok   one\nFAIL two (no match)\n")
            (d / "bad.status").write_text("1 9\n")
            (d / "hung.log").write_text("")
            text = cs.host_agent(cs.smoke_suites(d))
        self.assertIn("❌ Host agent: 2 suites failed", text)
        self.assertIn("- `two (no match)`", text)
        self.assertIn("- did not finish", text)
        self.assertIn("| ❌ bad | 1 | 9 s |", text)

    def test_run(self):
        needs = {"compat": {"result": "success"}, "switch": {"result": "skipped"}}
        self.assertIn("✅ CI passed", cs.run(needs))
        needs["host-agent"] = {"result": "failure"}
        text = cs.run(needs)
        self.assertIn("❌ CI failed", text)
        self.assertIn("- **host-agent**: failure", text)


if __name__ == "__main__":
    unittest.main()
