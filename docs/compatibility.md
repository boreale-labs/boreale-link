# Which versions work together

The shared agent, PlayGuard, PlayShelf and the Home Assistant integration are
released one by one. This page says which releases of the agent an app can take, and
which app must be updated first.

The two tables are written by `agent/compat.py` from the source of each release, and
CI fails when they no longer say what the code does. Do not edit them.

## The releases of the agent

What each one speaks, and the oldest release of each app that can use it. An app older
than that must be updated **before** the agent.

<!-- agents: written by agent/compat.py -->
| Agent | `relay` | `ipc` | `documents` | PlayGuard, from | PlayShelf, from |
| --- | --- | --- | --- | --- | --- |
| the next one (this source) | 1 | 4 | 1 | none released yet | none released yet |
| 0.3.0 | 1 | 3 | 1 | 1.4.0 | none released yet |
| 0.2.0 | 1 | 3 | 1 | 1.4.0 | none released yet |
| 0.1.0 | 1 | 3 | 1 | 1.4.0 | none released yet |
<!-- /agents -->

| Protocol | Between the agent and | Raised when | When the two differ |
|---|---|---|---|
| `relay` | every app (`bl:link`, `BL_RELAY_PROTOCOL`) | a structure or a command's meaning changes | the agent refuses the session, the app keeps its own connection |
| `ipc` | PlayGuard only (`pg:agent`, `AGENT_PROTOCOL`) | the same | the agent refuses the session and works on its own |
| `documents` | Home Assistant (`schema` of the documents, `SYNC_SCHEMA`) | a key changes meaning | the integration skips a document newer than it reads, and says so |

An app and an agent need the **same** `relay`, and PlayGuard the same `ipc` too. The
integration reads every `documents` up to its own.

## Release by release

<!-- matrix: written by agent/compat.py -->
|  | Agent 0.3.0 | Agent 0.2.0 | Agent 0.1.0 |
| --- | --- | --- | --- |
| PlayGuard 1.4.0 | ☑️ same protocols, not tried | ☑️ same protocols, not tried | ☑️ same protocols, not tried |
| PlayGuard 1.0.0 to 1.3.0 | no agent | no agent | no agent |
| PlayShelf, no release yet | not tried | not tried | not tried |
| boreale-ha 0.9.0 to 0.10.0 | ☑️ reads its documents, not tried | ☑️ reads its documents, not tried | ☑️ reads its documents, not tried |
| boreale-ha 0.1.0 to 0.8.0 | ❌ update boreale-ha first | ❌ update boreale-ha first | ❌ update boreale-ha first |
<!-- /matrix -->

- **☑️ not tried**: the two speak the same protocols, so neither refuses the other.
  Nobody has recorded running that exact pair on a console.
- **✅ / ❌ tried**: run on a console, with a link to the report.
- An app also carries an agent of its own. PlayGuard 1.4.0 compiled it from the source
  of 0.3.0, and shows it as version 1.4.0: that number is PlayGuard's, not the agent's.

## For the apps

`agent/compat.json` holds the same data. On `main` it knows the releases made after
the app that reads it:
<https://raw.githubusercontent.com/boreale-labs/boreale-link/main/agent/compat.json>

```json
{"schema": 1,
 "agents": [{"version": "0.3.0", "protocols": {"relay": 1, "ipc": 3, "documents": 1},
             "apps": {"playguard": "1.4.0", "pulka": null, "playshelf": null}}],
 "apps": {"playguard": [{"version": "1.4.0", "library": "0.3.0", "protocols": {"relay": 1, "ipc": 3}}],
          "pulka": [],
          "playshelf": []},
 "integration": [{"version": "0.10.0", "documents": 1}],
 "tried": []}
```

Lists are newest first. `agents[].apps` is the oldest release of the app that can use
that agent, `null` when none is out yet. `library` is the release (or the commit) of
this library the app was built with, `null` for an app from before the shared agent.
`integration[].documents` is `null` for a boreale-ha from before the agent, which
listens to other topics.

PlayShelf is about to be renamed Pulka, and its module id goes from `playshelf` to
`pulka` with it. Both keys are there and say the same, so a build finds itself under
either id. `playshelf` is written from `pulka` and goes once the rename is done; in
`tried`, use `pulka`.

What an app does with it:

1. **Before installing any build**, it compares its own numbers with `protocols` in that
   build's manifest (`boreale-link.json`). That is the check that counts: it comes with
   the file, it needs nothing else, and it holds for a build of `main` or of a pull
   request too. A manifest without `protocols` is from 0.3.0 or before: `relay` is its
   `protocol`, `ipc` is 3.
2. **Which agents can be installed**: the `agents` with its own numbers. When the latest
   release is not one of them, the newest that is can still be offered.
3. **Whether the app must be updated first**: an agent with a higher number than the
   app's. The version to ask for is `agents[].apps.<app>`; when it is `null`, or the file
   cannot be read, the app says to update without naming a version. A lower number is
   an agent too old for the app.

The file never opens what a manifest closes. It has a `schema`: a reader skips the keys
it does not know, and takes a newer one as absent.

## Keeping it right

- **A protocol is raised** in this library: run `agent/compat.py --update`. The first
  line of the first table then says which apps have no release that can follow.
- **A release is out** (the agent, an app or the integration): run it again and open a
  pull request. The nightly CI fails until then.
- **A pair was tried on a console**: add it to `tried` in `agent/compat.json`, then run
  it. All the fields are needed, and both versions must be releases:

  ```json
  {"app": "playguard", "version": "1.4.0", "agent": "0.3.0", "result": "works", "date": "2026-12-31", "source": "https://…"}
  ```

  `result` is `works` or `fails`.
