<div align="center">

<picture>
  <source media="(prefers-color-scheme: light)" srcset=".github/readme/banner-light.webp">
  <img src=".github/readme/banner-dark.webp" alt="boreale-link: your homebrew, on your home network" width="100%">
</picture>

### boreale-link — The shared link for Boréale homebrews.

What a Switch homebrew needs to talk to your home, over your own network.

[![latest release](https://img.shields.io/badge/dynamic/json?url=https%3A%2F%2Fraw.githubusercontent.com%2Fboreale-labs%2Fboreale-link%2Fmain%2F.release-please-manifest.json&query=%24%5B%27.%27%5D&prefix=v&label=release&color=blue)](https://github.com/boreale-labs/boreale-link/releases/latest)
[![license: GPLv3](https://img.shields.io/badge/license-GPLv3-blue.svg)](LICENSE)

[**Use&nbsp;it**](#use-it-in-your-homebrew) ·
[**Reference**](docs/reference.md) ·
[**The&nbsp;agent**](agent/README.md) ·
[**Releases**](https://github.com/boreale-labs/boreale-link/releases)

</div>

## From the console to the living room

```mermaid
flowchart LR
  app["Your homebrew"] --> link["boreale-link"]
  agent["The agent, when no app is open"] --> link
  link <-- "MQTT, TLS" --> broker["Your MQTT broker"]
  broker <--> home["Home Assistant, or anything else"]
```

[PlayGuard](https://github.com/boreale-labs/PlayGuard) uses it to show the time left in [Home Assistant](https://ha.boreale.dev/?utm_source=github&utm_medium=readme), and to take fifteen more minutes from there. Nothing goes through a cloud: the console talks to your own broker, and only that.

## What it does for you

- **It speaks MQTT 5.0 and 3.1.1.** A small client over any byte stream, with a last will, and a fallback from one version to the other.
- **It keeps the link private.** TLS through the Switch's own `ssl` service, with an optional certificate authority of yours.
- **It holds.** `online` and `offline` told to the broker, growing pauses between attempts, a console that slept past the keep-alive.
- **It fits in a sysmodule.** Written in C, no allocation, no thread of its own: the same code runs in an app and beside a static heap.
- **It lets homebrews share.** The broker's settings, the look, the installed homebrews, the update check and the bell, in `config/boreale/`.
- **It brings the agent.** The background sysmodule that keeps the link up while the app is closed, built from [`agent/`](agent/README.md).

It knows nothing of any homebrew in particular: the documents, the orders and the Home Assistant discovery belong to the one that uses it.

## Use it in your homebrew

Add it as a submodule (`library/boreale-link` by convention), compile
`source/*.c` with the homebrew's own toolchain and flags, and put `source/`
on the include path. A caller owns one `BlSession`, gives it where and who
(`BlSessionConf`), and drives it from its loop:

```c
bool connected;
const int sleep = bl_session_connect_due(&s, max_wait_ms, &connected);
if (sleep >= 0) return sleep;          // not connected yet: wait that long
if (connected) { /* publish what a new connection needs */ }
/* the homebrew's own work: bl_session_publish(&s, "state", …) */
if (bl_session_check(&s)) bl_session_poll(&s, wait_ms);
```

The library is compiled by the homebrew that uses it; the `Makefile` here only
runs the tests.

## Documentation

[`docs/reference.md`](docs/reference.md) lists every module and file, the
shared `config/boreale/` files with their `schema` rules, the agent's checks and
journal, and the tests. [`agent/README.md`](agent/README.md) covers the agent
sysmodule. [`docs/compatibility.md`](docs/compatibility.md) says which releases of the
agent, the apps and the Home Assistant integration work together.

## Contributing

[![CI](https://github.com/boreale-labs/boreale-link/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/boreale-labs/boreale-link/actions/workflows/ci.yml?query=branch%3Amain)

[`CONTRIBUTING.md`](CONTRIBUTING.md) has the build, the tests and the rules for
pull requests; [`SECURITY.md`](SECURITY.md) says how to report a vulnerability
privately. Releases are cut by release-please, see the [changelog](CHANGELOG.md).
Commits follow [Conventional Commits](https://www.conventionalcommits.org/).

```sh
make test   # the host tests, with the address and undefined-behaviour sanitizers
```

## How it's made

[![Human-led, AI-assisted](https://raw.githubusercontent.com/boreale-labs/boreale/main/branding/badge-ai.svg)](https://boreale.dev/how/?utm_source=github&utm_medium=readme)

boreale-link is built by [JigSawFr](https://github.com/JigSawFr), a full-stack
engineer who has shipped production software for years, with AI coding
assistants as part of the toolbox.

- **I decide**: architecture, scope, what ships and what doesn't.
- **AI helps write**: first drafts of code and tests, docs, and the translations.
- **I review everything**: every change is read, tested (on a real console when it touches
  the console) and signed before it reaches `main`.

Nothing in the library calls an AI service. More on [boreale.dev](https://boreale.dev/how/?utm_source=github&utm_medium=readme).

## License and credits

GPLv3 or later (see [LICENSE](LICENSE)).

This project is not affiliated with or endorsed by Nintendo.
