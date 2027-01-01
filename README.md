<div align="center">

<picture>
  <source media="(prefers-color-scheme: light)" srcset=".github/readme/banner-light.webp">
  <img src=".github/readme/banner-dark.webp" alt="boreale-link: MQTT and TLS for Switch homebrew" width="760">
</picture>

</div>

# boreale-link

A C library that connects a Nintendo Switch homebrew to an MQTT broker: MQTT 5.0 / 3.1.1 client, broker session, TLS through the console's `ssl` service, JSON writer and `key=value` reader. No allocation and no thread of its own, so the same code runs in an app and in a sysmodule with a static heap.

It does not define what goes over the link. The documents, the orders and the Home Assistant discovery belong to the homebrew, such as [PlayGuard](https://github.com/boreale-labs/PlayGuard), which it was extracted from.

[![latest release](https://img.shields.io/badge/dynamic/json?url=https%3A%2F%2Fraw.githubusercontent.com%2Fboreale-labs%2Fboreale-link%2Fmain%2F.release-please-manifest.json&query=%24%5B%27.%27%5D&prefix=v&label=release&color=blue)](https://github.com/boreale-labs/boreale-link/releases/latest)
[![CI](https://github.com/boreale-labs/boreale-link/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/boreale-labs/boreale-link/actions/workflows/ci.yml?query=branch%3Amain)
[![license: GPLv3](https://img.shields.io/badge/license-GPLv3-blue.svg)](LICENSE)

[Reference](docs/reference.md) · [Relay for other apps](docs/relay.md) · [Agent](agent/README.md) · [Compatibility](docs/compatibility.md) · [Releases](https://github.com/boreale-labs/boreale-link/releases)

```mermaid
flowchart LR
  app["The homebrew"] --> link["boreale-link"]
  agent["The agent sysmodule (app closed)"] --> link
  link <-- "MQTT, TLS" --> broker["MQTT broker"]
  broker <--> home["Home Assistant or any MQTT client"]
```

## Features

- **MQTT 5.0 and 3.1.1** over any byte stream, with a last will and a fallback from 5.0 to 3.1.1.
- **TLS** through the Switch's `ssl` service, with an optional private certificate authority.
- **Session**: `online` / `offline` availability, growing pauses between attempts, recovery after a sleep longer than the keep-alive.
- **JSON and `key=value`**: a writer into a fixed buffer, a reader without allocation, files that keep the keys a version does not know.
- **Shared files** in `config/boreale/`: broker settings, look, registry of installed homebrews, update check, notifications, icon cache.
- **Agent**: the optional sysmodule that keeps the link up while the app is closed, built from [`agent/`](agent/README.md).

## Use it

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

## Tests

```sh
make test   # host tests, with the address and undefined-behaviour sanitizers
```

## Documentation

[`docs/reference.md`](docs/reference.md) lists every module and file, the
shared `config/boreale/` files with their `schema` rules, the agent's checks and
journal, and the tests. [`agent/README.md`](agent/README.md) covers the agent
sysmodule. [`docs/relay.md`](docs/relay.md) is for another author whose app
publishes through the agent. The console probe that was built here is now
[boreale-probe](https://github.com/boreale-labs/boreale-probe). [`docs/compatibility.md`](docs/compatibility.md) says which releases of the
agent, the apps and the Home Assistant integration work together.

## Contributing

[`CONTRIBUTING.md`](CONTRIBUTING.md) has the build, the tests and the rules for
pull requests; [`SECURITY.md`](SECURITY.md) says how to report a vulnerability
privately. Releases are cut by release-please, see the [changelog](CHANGELOG.md).
Commits follow [Conventional Commits](https://www.conventionalcommits.org/).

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

[Monocypher](third_party/monocypher) (Loup Vaillant and others, BSD-2-Clause or CC0-1.0) signs the agent's requests to a Lantern server.
[Mbed TLS](https://github.com/Mbed-TLS/mbedtls) (Apache-2.0, devkitPro's build) connects it to a server whose key a person pinned.

This project is not affiliated with or endorsed by Nintendo.
