# Release summaries

`<version>.md` (`0.4.0.md`, no `v`) is what someone who only uses the agent should
know of a release. When the release is published, `agent-release.yml` puts it on its
page, above release-please's lists (`tools/release_summary.py`). The components
screen of the homebrews shows that page on the console, summary first.

Write it in a pull request while `chore(main): release X.Y.Z` is open (its title
gives the version), and merge it before that one:

- Start with `### 🌟 Highlights`, then a sentence or two and a few bullets: what one
  notices, not one line per pull request. No other heading named like a section of
  `release-please-config.json`: the console takes it for the start of the lists.
- A bullet reads best as `* 🔐 **Two or three words**: the rest`. On the console, its
  emoji becomes an icon when the homebrew has it (`resources/img/emoji/` of PlayGuard),
  and is dropped otherwise.
- Close with what to do before or after the update, if anything.
- In English, without links or HTML. The console keeps the first 16 KB of the page.

A release without a file has the lists alone. For a summary merged or changed after its
release, run `agent-release` by hand on `main` with the tag: the files of a
published release stay as they are.
