#!/usr/bin/env python3
"""agent/compat.py: the rules, on made-up releases. python3 agent/test_compat.py

Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
"""
import copy
import unittest

import compat


def agent(version, relay, ipc, documents=1):
    return {"version": version, "protocols": {"relay": relay, "ipc": ipc, "documents": documents}}


DATA = {
    "agents": [agent("0.9.0", 1, 3), agent("0.10.0", 1, 4), agent("0.11.0", 2, 4, 2)],
    "apps": {
        "playguard": [
            {"version": "1.3.0", "library": None, "protocols": {}},
            {"version": "1.9.0", "library": "0.9.0", "protocols": {"relay": 1, "ipc": 3}},
            {"version": "1.10.0", "library": "0.9.0", "protocols": {"relay": 1, "ipc": 3}},
            {"version": "1.11.0", "library": "0.10.0", "protocols": {"relay": 1, "ipc": 4}},
        ],
        "pulka": [{"version": "1.0.0", "library": "0.9.0", "protocols": {"relay": 1}}],
    },
    "integration": [{"version": "0.8.0", "documents": None}, {"version": "0.9.0", "documents": 1}, {"version": "0.12.0", "documents": 2}],
    "tried": [],
}
TRIED = {"app": "playguard", "version": "1.10.0", "agent": "0.9.0", "result": "works", "date": "2026-12-31", "source": "https://example.org/1"}


class Compat(unittest.TestCase):
    def setUp(self):
        self.data = compat.complete(copy.deepcopy(DATA))
        self.apps = {a["version"]: a["apps"] for a in self.data["agents"]}

    def rows(self, tried=()):
        self.data["tried"] = list(tried)
        lines = compat.tables(self.data, DATA["agents"][0]["protocols"])["matrix"].splitlines()
        return {cells[1].strip(): [c.strip() for c in cells[2:-1]] for cells in (line.split("|") for line in lines[2:])}

    def test_newest_first_by_number(self):
        self.assertEqual([a["version"] for a in self.data["agents"]], ["0.11.0", "0.10.0", "0.9.0"])
        self.assertEqual(self.data["apps"]["playguard"][0]["version"], "1.11.0")

    def test_the_app_to_update_to(self):
        self.assertEqual(self.apps["0.9.0"], {"playguard": "1.9.0", "pulka": "1.0.0", "playshelf": "1.0.0"})
        # pg:agent moved: PlayGuard must follow, PlayShelf does not use it.
        self.assertEqual(self.apps["0.10.0"], {"playguard": "1.11.0", "pulka": "1.0.0", "playshelf": "1.0.0"})
        # bl:link moved: no release follows yet.
        self.assertEqual(self.apps["0.11.0"], {"playguard": None, "pulka": None, "playshelf": None})

    def test_a_renamed_app_is_found_under_both_ids(self):
        self.assertEqual(self.data["apps"]["playshelf"], self.data["apps"]["pulka"])
        # One app, one row and one column on the page.
        page = compat.tables(self.data, DATA["agents"][0]["protocols"])
        self.assertEqual(page["matrix"].count("PlayShelf 1.0.0"), 1)
        self.assertEqual(page["agents"].splitlines()[0].count("PlayShelf"), 1)
        # The old id is written from the new one, never read back.
        stale = {**self.data, "apps": {**self.data["apps"], "playshelf": []}}
        self.assertEqual(compat.complete(stale)["apps"]["playshelf"], self.data["apps"]["pulka"])

    def test_cells(self):
        rows = self.rows()
        same, update, old = "☑️ same protocols, not tried", "❌ update PlayGuard first", "❌ agent too old"
        self.assertEqual(rows["PlayGuard 1.11.0"], [update, same, old])
        self.assertEqual(rows["PlayGuard 1.9.0 to 1.10.0"], [update, update, same])
        self.assertEqual(rows["PlayGuard 1.3.0"], ["no agent"] * 3)
        self.assertEqual(rows["PlayShelf 1.0.0"], ["❌ update PlayShelf first", same, same])

    def test_integration_reads_older_documents(self):
        rows, reads, update = self.rows(), "☑️ reads its documents, not tried", "❌ update boreale-ha first"
        self.assertEqual(rows["boreale-ha 0.12.0"], [reads] * 3)
        self.assertEqual(rows["boreale-ha 0.9.0"], [update, reads, reads])
        self.assertEqual(rows["boreale-ha 0.8.0"], [update] * 3)

    def test_tried(self):
        self.assertEqual(self.rows([TRIED])["PlayGuard 1.10.0"][2], "[✅ works, tried](https://example.org/1)")
        self.assertEqual(self.rows([{**TRIED, "result": "fails"}])["PlayGuard 1.10.0"][2], "[❌ fails, tried](https://example.org/1)")
        compat.check_tried(self.data)
        for wrong in ({"agent": "9.9.9"}, {"version": "9.9.9"}, {"app": "other"}, {"result": "maybe"}, {"note": "x"}):
            with self.subTest(wrong), self.assertRaises(SystemExit):
                compat.check_tried({**self.data, "tried": [{**TRIED, **wrong}]})

    def test_this_source_has_every_number(self):
        self.assertTrue(all(n >= 1 for n in compat.this_source().values()))


if __name__ == "__main__":
    unittest.main()
