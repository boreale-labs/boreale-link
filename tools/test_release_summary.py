#!/usr/bin/env python3
"""tools/release_summary.py, and the summaries themselves. python3 tools/test_release_summary.py

Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
"""
import re
import unittest

import release_summary as rs

NAMES = rs.sections()
HEADING = "## [0.4.0](https://example.org/compare/v0.3.0...v0.4.0) (2026-12-31)"
LISTS = "### 🚀 Features\n\n* **agent:** a thing\n\n\n### 🐞 Bug Fixes\n\n* **http:** another"
NOTES = f"{HEADING}\n\n\n{LISTS}\n"
SUMMARY = "### 🌟 Highlights\n\nIn short.\n\n* 🔐 **One**: two\n"


class Summary(unittest.TestCase):
    def test_goes_between_the_heading_and_the_lists(self):
        self.assertEqual(rs.with_summary(NOTES, "0.4.0", SUMMARY, NAMES), f"{HEADING}\n\n{SUMMARY}\n{LISTS}\n")

    def test_again_changes_nothing_and_a_new_one_replaces_it(self):
        once = rs.with_summary(NOTES, "0.4.0", SUMMARY, NAMES)
        self.assertEqual(rs.with_summary(once, "0.4.0", SUMMARY, NAMES), once)
        other = rs.with_summary(once, "0.4.0", "### 🌟 Highlights\n\nOther.", NAMES)
        self.assertNotIn("In short.", other)
        self.assertIn(LISTS, other)

    def test_breaking_changes_stay(self):
        notes = NOTES.replace(LISTS, f"### ⚠ BREAKING CHANGES\n\n* gone\n\n{LISTS}")
        self.assertIn("* gone", rs.with_summary(notes, "0.4.0", SUMMARY, NAMES))

    def test_crlf(self):
        self.assertEqual(rs.with_summary(NOTES.replace("\n", "\r\n"), "0.4.0", SUMMARY, NAMES),
                         rs.with_summary(NOTES, "0.4.0", SUMMARY, NAMES))

    def test_other_notes_are_refused(self):
        for notes in ("", "First release.", NOTES.replace("[0.4.0]", "[0.4.01]"), HEADING,
                      f"{HEADING}\n\n## 0.3.0\n\n{LISTS}"):
            with self.assertRaises(ValueError):
                rs.with_summary(notes, "0.4.0", SUMMARY, NAMES)

    def test_the_summaries_written(self):
        for path in (rs.ROOT / ".github" / "release-notes").glob("*.md"):
            if path.name == "README.md":
                continue
            with self.subTest(path.name):
                text = path.read_text(encoding="utf-8")
                self.assertRegex(path.name, r"^\d+\.\d+\.\d+\.md$")
                self.assertTrue(text.startswith("### "))
                self.assertFalse(set(re.findall(r"^### (.*)$", text, re.M)) & NAMES)
                self.assertNotRegex(text, r"(?m)^##? |<|\]\(|https?://")
                self.assertLess(len(text.encode()), 8 * 1024)


if __name__ == "__main__":
    unittest.main()
