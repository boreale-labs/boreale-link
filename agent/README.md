# boreale-link — the remote link in the background

An optional Atmosphère sysmodule that keeps PlayGuard's remote link (MQTT,
Home Assistant: [`docs/home-assistant.md`](https://github.com/boreale-labs/PlayGuard/blob/main/docs/home-assistant.md)) up
while PlayGuard is closed. Without it the link only runs while PlayGuard is
open; with it, the console stays online, publishes its state and play time,
and carries out the orders Home Assistant sends, whatever is running.

It is **optional**: PlayGuard carries a copy and installs it from *Console ›
Optional modules*, which also starts it, stops it, updates it and removes it;
it is also its own download (`boreale-link.zip`, to extract at the SD-card
root). It does nothing until *Console › Remote access* is set up.

When the agent on the SD card is not the one PlayGuard carries (another
build, or another protocol of `pg:agent`), PlayGuard offers the update at
start-up (*Later* skips that build). An update asks the agent to leave the
broker (`bl:link`'s Shutdown; it comes back by itself after two minutes if
nothing stopped it), stops it, keeps the previous `exefs.nsp` as
`exefs.nsp.bak`, starts the new one and waits up to 10 s for its `Hello`; when
it does not answer, the new one is stopped and the previous one put back and
started again (PlayGuard's `source/action/agent_update.cpp` on the kit's `sysmodule_flow`, host-tested in
boreale-kit's `tests/sysmodule_flow/`).

## What it does

- Connects to the broker set in `sd:/config/boreale/link.conf` (the same
  settings as PlayGuard, its password plain or sealed for the console, never
  written back; same session engine: `modules/playguard/sync/sync_engine.c` on
  boreale-link's `bl_session.c`),
  as the client `bl-<id>-link`, with `offline` as its last will. `<id>` is
  this system's: on an emuMMC it differs from the sysMMC's, so the two are
  two devices ([`docs/sync-protocol.md`](https://github.com/boreale-labs/PlayGuard/blob/main/docs/sync-protocol.md)).
- Every `poll_s` seconds, reads the parental controls and the play timer
  through PlayGuard's own service layer (`modules/playguard/core/`), and the play log of
  the last 7 days (`pdm:qry`, no game names: those come from `names.txt`,
  which PlayGuard writes), and publishes `state`, `activity` and, after
  midnight, the finished day. `state` and `system` go out when they change
  (their `ts` and `uptime_s` aside), else every 5 minutes as a heartbeat; the
  availability topic, not their silence, tells that the console is gone.
- Adds the time of the homebrews given to an account in PlayGuard
  (`nand/<system>/homebrew_owners.json`, `schema` 1, read only) to that
  account's, today, on the finished day and in the week: the console opens no
  account in a forwarder. A launch in which an account was opened ("choose a
  user at launch") is the console's to count and is left out, so nothing
  counts twice. The console's total, `homebrew_s` and the limits do not
  change, and a day already published is not published again. The file is read
  with each read of the play log; absent, unreadable, of a newer schema, or
  still changing after three tries, the accounts have the console's own
  figures alone and `agent.log` says why (module `owners`). See
  `modules/playguard/sync/sync_owners.h` and `playlog_owner_days`.
- Publishes the icon of the game played when the broker does not have it
  yet and the Boréale homebrews' shared icon cache on the SD card does
  (`config/boreale/cache/icons/`, boreale-link's `bl_cache`), streamed from
  the file a piece at a time;
  every other icon is PlayGuard's to publish (no `ns` here to read one).
- Carries out orders **only under the *auto* policy**, through the same gate,
  unlock and relock as PlayGuard (`modules/playguard/sync/sync_exec.c`). Under *ask*,
  orders wait on the broker until PlayGuard opens and asks on the console.
- Lets a retained **one-shot order expire** (extra time, "no more play today",
  lock now, a button press): an order sent while the console was away waits on
  the broker and would be carried out at its return, days later. The order
  can say when it was sent, as a versioned JSON object
  (`{"schema":1,"ts":1764797000,"value":"45"}`; `ts` in POSIX seconds, plain
  text stays accepted and is never judged). One retained longer than
  `order_ttl_min` in `sync.conf` (30 minutes, `0` never expires), plus five
  minutes for the console's clock, is not carried out: the agent clears it on
  the broker, reports it as an event refused with the reason `expired` and
  journals it at Info level. When the console's clock cannot tell how old a
  stamped retained one-shot is, the order is refused the same way: with the
  reason `clock_unknown` when the clock is not set, `clock_behind` when the
  stamp is later than the console's clock by more than the five minutes of
  tolerance (a reset clock would make an old order look fresh). The agent
  journals it at Warning level; Home Assistant sees the refusal in the same
  `command_rejected` event and last result. `order_ttl_min = 0` turns every
  one of these checks off. A live order, a plain-text order (no stamp) and the
  settings (limits, bedtime, switches) are never judged by the clock and stay
  retained without a delay. An envelope with a newer
  `schema` is refused as `invalid`, never guessed at.
- Puts the usual limit back by itself the day after extra time, as PlayGuard
  does (not while the lower limit would stop the game in progress, on the
  same weekday a week later), with or without a broker, and tries again every
  5 minutes while it cannot. The day after "no more play today", or when
  the usual limit was "no limit", it leaves the question to PlayGuard.
- Checks, when `agent.conf` asks (both checks are on by default), the newest Atmosphère, hekate,
  sys-patch, firmware, Home Assistant integration and agent (Switch 1 only), and the console's clocks
  against a time server, from a thread of its own (every 12 h and 24 h, retried
  after a failure): `latest.conf` and the `latest` and `clock` of `system`. See
  the library's README, « What the agent checks ».
- Applies the play timer's **local rules** with or without a broker
  (`modules/playguard/sync/sync_rules.h`). PlayGuard keeps the week the parent
  set in `nand/<system>/rules.json` (`schema` 1: `nominal`, seven limits
  Sunday first in minutes, 1440 for none; `active`); every 60 s, while
  PlayGuard's module is on and PlayGuard is closed, the agent reads it, the
  console's limits and today's play time (1952), and writes the limits that
  differ through the same gate as an order (`sync_exec`, `LimitsWeek`). The
  effective week is never above the nominal one: a limit above it is lowered at
  once, one the agent lowered is raised again when the rule allows it, and one
  someone else set is left alone. Switching the rules off (`active` false) puts
  the nominal week back on the days the agent had lowered. What the agent
  wrote is in `sync/rules_state.txt`. No `rules.json`, an unreadable or newer
  one: the console is left as it is. If the agent stops, the console keeps the
  last effective week, at or below the nominal one. **Eye-care pauses** (`breaks`: `{"interval":30,"pause":5}`,
  minutes, `sync_breaks.h`): the console only has one limit per day, so the
  agent arms today's limit at the end of the block, `min(limit, t0 + interval)`,
  where `t0` is the play time at the block's start. At that limit the console
  says time is up (the game goes on: it is the console's warning mode). A
  `pause` minutes without the play time moving (sleep, HOME menu, console
  off: seen at the first reading after it) starts a new block; playing on past
  the alarm starts one there. They apply only while the console warns without
  suspending the game and its end-of-time alarm is on (1458), and only to
  today; else the nominal week is back. The block is kept in memory: an agent
  that restarts begins one where the play time is. The pauses are also set
  from Home Assistant: the numbers *Break interval* (`break_interval`, minutes,
  0 turns them off) and *Break length* (`break_pause`, the length needs them
  on, and shorter than the interval) rewrite `breaks` in `rules.json`, every
  other key kept, when the file exists and is readable (else `no_rules`) and
  PlayGuard is not open (it then takes the order). The state tells them
  (`breaks`: `interval_min`, `pause_min`, `next_ts`, null when not known), and
  the *Next break* sensor is the time the block in progress ends, while
  someone plays and the pause is armed. The weekly budget is set the same
  way: the number *Weekly limit* (`week_budget`, minutes, 0 takes it off)
  rewrites `week_budget_min` in `rules.json` (every other key kept, `no_rules`
  without the file), and the state's `week` object tells `budget_min`,
  `played_min` and `left_min` (null without a budget, or while the week cannot
  be told), for the sensors *Played this week* and *Left this week*. With no broker set, the
  agent runs the rules and nothing else. **The weekly budget** (`week_budget_min` in `rules.json`, minutes, 0 or
  absent for none; `week_first_day`, 0 = Sunday, 1 when absent): today's limit
  is the nominal one capped by what the week still has this morning, written
  once; the days to come follow what is left, written ahead so that midnight
  is covered (rewritten only when they fall by 15 min); the days gone by keep
  their nominal limit. What was played comes from `sync/week_ledger.txt`
  (`schema` 1, one `YYYY-MM-DD=seconds` line per local date, the last value of
  the console's counter, the 14 newest dates) and from the play log (pdm), the
  larger of the two. A clock set back does not give the budget back. See
  `modules/playguard/sync/sync_week.h`.
- Changes nothing when PlayGuard was in read-only mode, or when the firmware
  is not the one PlayGuard last ran on (a system update PlayGuard has not
  checked): `nro_state.txt`.

## With PlayGuard open

The agent stays the only MQTT client, so Home Assistant never sees the
console go offline. PlayGuard holds a session on the agent's IPC service
`pg:agent` ([`agent_ipc.h`](../modules/playguard/sync/agent_ipc.h)): in the
foreground it is the only one reading the parental controls and pushes what it
reads; orders go to PlayGuard, which applies its policy, its PIN check and its
change history. When PlayGuard closes or goes to the background, the agent
reads the console again by itself, carries out the orders (those PlayGuard had
not taken yet included) and applies the local rules. *Console › Remote access* then says
*Online · through the agent*; when PlayGuard opens, it adopts the agent's
records and imports what the agent changed into its history. Started or
stopped from *Console › Optional modules*, the link moves between the agent and
PlayGuard's own session at once.

## Without PlayGuard's module

PlayGuard's part of the agent (reading the parental controls, the state and
activity documents, the discovery, carrying out its orders) runs only while
PlayGuard's registry file `sd:/config/boreale/apps/playguard.conf` has
`publish=1` and the `.nro` it names is on the SD card (PlayGuard writes the
file at each start). Otherwise the agent keeps to the console's own documents
(`availability`, `system`, `notices`, `capabilities`) and the homebrews that
relay through it, and `playguard` is not in `capabilities`. The file is read
every few seconds: the module comes on or goes off without restarting the
agent, and the orders the broker kept come back when it is on again. An agent
installed by hand before PlayGuard has run once stays in this state.

## The waiting backups

A backup an app did not finish sending is sent by the agent once the app is
closed, on the version checks' thread: see
[the library's reference](../docs/reference.md#the-waiting-backups). It reads
`sd:/config/boreale/outbox/` every 10 s; without a `send.bin` there, nothing
changes. When one is due, the sockets come up even with the link off. Its
memory (some 72 KiB) is taken from the heap only while a `send.bin` waits.
The journal says the homebrew, the tries and the reason, never a token or a
key. Not on a Switch 2 yet.

## Files

In `sd:/config/boreale/playguard/`, as PlayGuard's: it reads `sync.conf` and
`sync/profiles.txt`, shared by every system on the SD card; in this system's
folder, `nand/<system>/sync/` (`sysmmc`, `emummc` or `unknown`, as PlayGuard
names it), it reads `nro_state.txt`, `names.txt` and `icons.txt` and writes
`agent_icons.txt` (the icons it published itself),
`agent_state.txt` (what it changed: extra time, console lock, a relock
pending; `schema` 1; `nro_save` is the `save` number of the `nro_state.txt` they follow, which tells whose records are the last whatever the console's clock says), `app_seen.txt` (when PlayGuard last opened and closed, published as `console.app_launched` and
`console.app_closed` in the state document; `schema` 1), `orders_done.txt` (the orders done that the broker may still hold, so that a console restarted meanwhile does not carry one out twice; `schema` 1), `agent_events.log` (the orders it carried out, imported into
PlayGuard's history) and `agent_watchdog.log` (where its loop stopped, when
it stopped; PlayGuard's report shows the last lines; the time the console slept is not counted in a read's duration); a report asked for from
Home Assistant goes to
`logs/reports/` with PlayGuard's. In `sd:/config/boreale/` it reads `agent.conf` (its checks, the journal's level and rotation) and writes `latest.conf`, `agent.log`, its journal, and `agent-pulse.log`, a short line every minute while the console is up (every 5 s in the two minutes after a wake) that dates a console that froze (the library's reference, « The agent's journal » and « The agent's life marks »). At boot it waits up to 10 s for the SD card,
then tries again every 30 s.
Details: [`docs/sync-protocol.md`](https://github.com/boreale-labs/PlayGuard/blob/main/docs/sync-protocol.md).

PlayGuard's folder was `sd:/config/playguard/`. PlayGuard moves it; the agent
moves nothing ([`source/agent_home.h`](source/agent_home.h)). While `sync.conf`,
`nand/` or `sync/profiles.txt` is still there and not in the new folder, the
agent reads none of PlayGuard's files and writes nothing in the new folder: the
remote link and the local rules wait, `agent.log` says what for, and it takes
the folder up as soon as the move is done, without a restart. The console's own
parental controls go on meanwhile. PlayGuard and the agent of different `ipc`
numbers do not pair ([compatibility](../docs/compatibility.md)).

## Services and stacks

What the agent's `boreale-link.json` lets it open, read off the code (nothing
measured on a console). `sm` refuses whatever the file does not list, by exact
name, with `0x1015`: `check_services.py` compares the file with the sources, and
CI runs it. Only `sm`, `fs` and `time` stay
open for the whole run; every other session is opened for one read and closed
right after, and the sockets stay up once the first connection made them.

| Service (`service_access`) | Used by | Held |
|---|---|---|
| `fsp-srv` | the SD card (`fsInitialize`, one session) | the whole run |
| `time:u` | `timeInitialize`; the clock check (`time_clock_snapshot` and `time_network_accuracy` try `time:s` first, which the apps have and the agent does not, then read the same clocks here: the agent never sets one) | the whole run |
| `pctl:a`, `pctl:s`, `pctl:r` | the parental-control session, libnx takes the first that answers | one order, then closed |
| `set:sys`, `set` | firmware version at boot, model, nickname (`set:sys`); region, language of a title (`set`) | one read |
| `spl:`, `spl:mig` | Atmosphère's mark at boot (`splGetConfig` 65000); the key that opens the access an app sealed (`device_key_of`) | boot only; one derivation |
| `pm:info` | which program asks `bl:link` for a session (`hbl`, or its program id) | the whole run |
| `psm`, `ts`, `apm`, `omm`, `nifm:u` | the console readings thread (battery, temperature, performance mode, operation mode, network) | one read each |
| `pdm:qry` | the play log (today, the week) | one read |
| `bsd:u`, `bsd:s`, `sfdnsres`, `ssl` | the broker, the version checks, SNTP; `ssl` per TLS connection | sockets: from the first connection; `ssl`: per connection |

It offers two services (`service_host`): `pg:agent` for PlayGuard and `bl:link`
for the other homebrews. When one cannot be registered, `agent.log` says why
once, at start.

`csrng` was listed until boreale-link's first agent commit but nothing calls
it (libnx's `randomGet` reads the kernel's entropy, not `csrng`), so it was
removed. `ns` and `acc:u*` are not listed on purpose: the agent never reads
the games or the accounts (`playstats_fetch` and the account lists are the
apps' side of the shared module).

Memory: a static 1.5 MiB heap (`INNER_HEAP_SIZE`, 256 KiB of it for the
sockets' buffers), a 64 KiB main stack (the manifest) and five stacks made by
`threadCreate`: 24 KiB for the IPC server, 16 KiB for the readings thread and the life
marks' thread, 24 KiB for the checks thread, 8 KiB for the watchdog (and 8 KiB for each `omm` call,
which lives for one call). Counting stack frames of the host build at `-O2`
(`-fstack-usage`, x86-64, so only an order of magnitude), the deepest path of
the checks thread (`checks_thread` 2.0 KiB, `bl_http_get` 1.4 KiB, the logger
0.8 KiB and `vsnprintf` under it) stays near 6 KiB of its 24, so there is
room, but a smaller stack saves a few KiB of a 1.5 MiB heap and nothing
measured on a console says it is safe: the sizes stay until the `system`
document's `heap used` and a high-water mark of each stack can be read on one.

## Build

The agent compiles boreale-kit's console helpers (`source/core`), and the kit
carries this library as a submodule, so the library cannot carry the kit back: it
is built with the kit **beside** it (`../../boreale-kit` from this folder).

- **From an app**, which has this library and the kit side by side
  (`library/boreale-link`, `library/boreale-kit`):

  ```sh
  make -C library/boreale-link/agent AGENT_VERSION=1.2.0   # -> out/boreale-link.nsp (needs devkitPro, DEVKITPRO set)
  ```

  PlayGuard's and PlayShelf's `make agent` (and `make`, the .nro with the agent
  bundled in its romfs) do that.

  `AGENT_BUILD` (optional) is the full build, which tells two builds of one
  version apart (`1.4.0-dev.5+a1b2c3d`). The agent publishes it as
  `versions.agent_build` of the system document and `console.agent_build` of
  the state, `null` when unknown, and prints it in its report. Left unset, it
  is the short commit of this library's checkout. `versions.agent` keeps
  meaning the version alone.

  `AGENT_SOURCE` and `AGENT_CHANNEL` say where the build comes from (below). An
  app that compiles the agent with its own version passes its module id:
  `AGENT_SOURCE=playguard AGENT_CHANNEL=release`. Left unset, both are unknown.
- **From this repository**, as the CI and a release do: check boreale-kit out at the
  commit `KIT_REF` names, next to this repository, then `make` here and
  `AGENT_VERSION=1.2.0 ./dist.sh`.

- **On a desktop** (`agent/host/`): the same `main.c` against a made-up console,
  to test what the agent publishes with a real broker. See
  [`host/README.md`](host/README.md).

## On a Switch 2 (kaiHEN)

The same agent builds as a kaiHEN plugin
([`source/host_kaihen.c`](source/host_kaihen.c)). There is no Atmosphère there:

```sh
make -C agent -f switch2.mk AGENT_VERSION=1.2.0   # ounce-devkit, boreale-kit (and sw2-notify-lib, for the cards) beside this library
```

`out/switch2/kaihen/plugins/boreale-link/` holds what goes on the SD card:
`boreale-link.nso` and `toolbox.json`. **kaiHEN 1.0.0 starts it at its own
launch**, as every plugin without a `flags/manual.flag`; a card still on an
older kaiHEN reads `"auto_start": false` and leaves it to a homebrew. To keep it
from starting, or if the console no longer gets through kaiHEN's launch, take
the card out and either delete `kaihen/plugins/boreale-link/` or put an empty
`flags/manual.flag` in it. Starting with kaiHEN was not seen on a console yet.

It looks for no new version there: `check_versions` is read as off, whatever
`agent.conf` says, and the versions an earlier plugin read are taken out of
`latest.conf`. The clock check stays.

## Cards on the screen (Switch 2)

With `notify=1` in `sd:/config/boreale/agent.conf`, **off by default**, the
Switch 2 plugin shows a card over the game for six seconds when the time left
runs low (the warning's threshold), when time is added for today, and when the
limit or bedtime is reached while the console's own alarm is off. The words
come from `sd:/config/boreale/agent-cards.txt`, which PlayGuard writes in the
console's language (the library's reference, « The cards' words »). The Switch
1 build has none of this.

The cards are drawn by [sw2-notify-lib](https://github.com/ItsNerisma/sw2-notify-lib)
(MIT, with stb and libounce/libkaihen parts), pinned in [`NOTIFY_REF`](NOTIFY_REF).
`switch2.mk` uses it when it finds it beside this library
(`../../sw2-notify-lib`, or `NOTIFY=<path>`) and builds the plugin without the
cards otherwise. With it, `sw2-notify-lib-LICENSES.md` is written next to the
`.nso` and must be shipped with it.

**Not tried on a console.** The library borrows about 8 MiB while a card is up,
on top of the plugin's heap, and takes over the screen's routing for that time:
whether kaiHEN grants the memory and what the card hides are unknown.

## The oldest kaiHEN supported

**kaiHEN 1.0.0**, the original being ouncebrew/kaihen; forks are named when the
release tells them apart, and are not promised. `console_kaihen_support_read()` (and
`ConsoleLive.kaihen_support`) tells a homebrew which case it is in, to say so;
it keeps running either way:

| `ConsoleKaihen` | When |
|---|---|
| `Ok` | the running HEN speaks protocol 15 (1.0.0's) or later |
| `Old` | it speaks an earlier one, or could not be asked and the card's release is a dated one |
| `Restart` | the card holds 1.0.0 or later, the running HEN is older: restart the console |
| `Unknown` | not a Switch 2, or nothing said |

Release numbers are never compared as numbers: `1.0.0` would sort before
`20261219.1`.

| | Atmosphère sysmodule | kaiHEN plugin |
|---|---|---|
| Started by | `boot2`, or PlayGuard | a homebrew, after each boot |
| PlayGuard reaches it | `smGetService("pg:agent")` | `henOpenPlugin("boreale-link")`: the same commands on the session |
| `bl:link` (the other homebrews) | offered as a service | on a session of the plugin: `bl_relay_nx` opens it through HEN and says `BlRelayCmd_Attach` first |
| Stopped by | `bl:link`'s `Shutdown`, or `pm:shell` | HEN's plugin stop |
| What it may open | `service_access` | what kaiHEN gives a plugin |

The `capabilities` and `system` documents say `"platform": "switch2"`; the
`system` document also gives `hardware.model` `switch2` and `versions.kaihen`
(the `version` of `sdmc:/kaihen/system.json`, the release on the card), and no
`atmosphere` nor `hekate`. A homebrew reaches the relay only while the plugin
runs, so after PlayGuard started it.

`versions.kaihen_fork` says whose kaiHEN it is, and the discovery device shows
it beside the release. The plugin and the relay use only what the forks share.

| Value | How it is known |
|---|---|
| `okaihen` | its running HEN answers a command only it has (it reads its notification setting, changes nothing) |
| `sean` | the card's release is one only SeanHeuc/kaihen published |
| `ouncebrew` | the card's release is one only ouncebrew/kaihen (the original) published |
| `unknown` | anything else: a release both published (1.0.0 among them), a newer one, a local build |

Sean's fork and the original answer HEN the same way, so only the release tells
them apart: the list is `KAIHEN_RELEASES` in
`modules/playguard/core/console_info_pure.c`, and a new release reads as
`unknown` until it is added there.

It reads and writes as on a Switch 1, under the same rule: it changes the
console only when `nro_state.txt` says read-only is off for this firmware,
which on a Switch 2 takes PlayGuard's developer mode and its confirmation.
**Untried on a console**: which services kaiHEN lets a plugin open, the plugin's
threads and memory, PlayGuard's session on it, the fork read from HEN, a homebrew's relay and every write.

## Which agent runs, and whether there is a newer one

The `system` document (`<prefix>/<id>/system`, retained, `schema` 1) says it. The
words are those of the `version.txt` boreale-kit writes beside the module
(`source=`, `channel=`), but these come from the build itself, so they hold for
an agent copied by hand too:

```json
{"schema": 1,
 "versions": {"app": "1.5.0+abc1234", "agent": "0.4.0", "agent_build": "0.4.0+2bd4996",
              "agent_source": "boreale-link", "agent_channel": "release"},
 "latest": {"checked": 1792000000, "integration": "0.9.0", "agent": "0.5.0"}}
```

(The other keys are left out here.)

| Key | Values |
|---|---|
| `versions.agent` | The version alone, `X.Y.Z` |
| `versions.agent_build` | The full build: `0.4.0+2bd4996` (a release), `0.4.0-pr101+1f0a059`, `0.4.0-main+2bd4996`, `0.4.0-dev+2bd4996` (any other build) |
| `versions.agent_source` | Whose numbers `versions.agent` follows: `boreale-link` for a build of this repository, the module id of the app that compiled it otherwise (`playguard`, `playshelf`, which becomes `pulka`) |
| `versions.agent_channel` | `release`, `main`, `pr`, or `commit` (any other build). A `main` or `pr` build carries the last release's version |
| `latest.agent` | The newest release of this library, `X.Y.Z`. Read with the others every 12 h (`check_versions`); pre-releases do not count |

How a reader compares, the rules boreale-kit has on the console:

- **`agent_source` is `boreale-link`**: `versions.agent` compares with
  `latest.agent`, never with `versions.app`, and only when `agent_channel` is
  `release`. Another channel was picked on purpose: no update is offered.
- **`agent_source` is an app's id**: the version is that app's. PlayGuard's
  compares with `versions.app`; never with `latest.agent`.
- **`agent_source` is `null` or absent** (an agent from before these keys, or a
  build that does not say): it is not known whose numbers these are. A reader
  keeps what it did before.
- **A value a reader does not know**: nothing is compared.

`latest` is absent when the checks are off or `publish_hardware` is; `latest.agent`
is `null` until it was read, for up to 12 h after an update from an agent that did
not look for it. The keys were added to schema 1: a reader from before skips them,
and an agent from before leaves them out.

## Release

A release of this library (a `vX.Y.Z` tag) carries the agent. The console probe,
once built here, has its own repository,
[boreale-probe](https://github.com/boreale-labs/boreale-probe).

| Asset | What it is |
|---|---|
| `boreale-link.zip` | The SD card's layout (`atmosphere/contents/4200000000504741/`: `exefs.nsp`, `flags/boot2.flag`, `toolbox.json`, `LICENSE.txt`), to unzip at its root; reproducible |
| `boreale-link.nsp` | The exefs alone |
| `boreale-link.json` | The agent's manifest, which the homebrews read |
| `SHA256SUMS.txt` | The sums of all of the above |

release-please makes the release a **draft**;
`.github/workflows/agent-release.yml` builds the files, attaches them and only then
publishes it, so `releases/latest` never names a release without its manifest. If
that fails, the release stays a draft: run the workflow by hand with the tag. Run
without a tag it is a dry run: everything is built and checked, nothing is
published.

A published release is immutable: its files and its tag no longer change, only its
title and notes. A wrong file is fixed by the next version.

Before publishing, it also puts the summary of the release, when there is one, above
the list of changes: [`.github/release-notes/`](../.github/release-notes/README.md).

### The manifest

`boreale-link.json`, `schema` 1 (a key added keeps it, a reader skips what it
does not know):

| Key | What it holds |
|---|---|
| `name`, `version` | `boreale-link`, the library's version |
| `protocol` | The `bl:link` protocol the agent speaks (`BL_RELAY_PROTOCOL`) |
| `protocols` | All of them: `relay` (the same number), `ipc` (`pg:agent`'s, for PlayGuard), `documents` (the `schema` of what it publishes); which releases that suits: [`docs/compatibility.md`](../docs/compatibility.md) |
| `tid`, `sha256` | The program ID, the nsp's SHA-256 |
| `kit`, `commit` | The commits of boreale-kit and of this library it was built from |
| `files` | One entry per console: `platform`, `name`, `size`, `sha256` |

`protocols`, `commit` and `files` came with 0.4.0. A module whose contract with its app is the
rescue proof (PlayGuard's rescue module) puts `RESCUE_PROOF_FORMAT`
(`modules/playguard/core/rescue.h`) in `protocol`.

### Builds of a pull request or of main

`ci.yml` builds the agent the way a release does (`components.yml`) and keeps it
as an artifact named after the build,
`boreale-link-<version>-<ref>-<commit>-agent`:
`boreale-link-0.3.0-pr101-1f0a059-agent`. The artifact holds its files and its
manifest. The version is the last release's, so a build is older
than the release that follows it; its full build is `0.3.0-pr101+1f0a059`
(`0.4.0+2bd4996` for a release, `0.4.0-dev+2bd4996` for a run by hand on
another branch, where `<ref>` is `dev`). The agent is built with `AGENT_SOURCE=boreale-link`
and the channel `pr`, `main`, `release`, or `commit` for that last one.

`KIT_REF` is the commit of boreale-kit the agent is built with: it moves in a pull
request of its own, tested by `ci.yml`, never by a release.

It links PlayGuard's module (`../modules/playguard/`: its C service layer in
`core/`, the remote link's documents and orders in `sync/`, the play log in
`util/`), this library (`../source/`) and the kit's console helpers; its own
code is `source/main.c` (the loop), `source/agent_core.c` (what the loop and the
IPC thread share), `source/agent_ipc.c` (the HIPC server) and
`source/agent_relay.c` (the `bl:link` sessions). Their host tests are the
apps': PlayGuard's `tests/` build them from this submodule.

Program ID `0x4200000000504741`, in the private range homebrew sysmodules use.
Static heap 1.5 MiB, 256 KiB of it the network service's room for the socket
buffers; one TCP socket, on two `bsd` sessions (the watchdog shuts it down
when a call on it hangs); TLS through the console's `ssl` service, and through
mbedTLS (devkitPro's `switch-mbedtls`) for a Lantern server whose key a person
pinned, which the service cannot check.

PlayGuard's `make test` also runs `tests/agent_e2e/`: the session engine and the relay
service, assembled as `main.c` does without libnx, against a real MQTT broker
(mosquitto, its command-line clients watching and driving it). It covers the
console's documents on connection, a relayed homebrew, PlayGuard's orders, and
the module going off and on. Without mosquitto it skips itself; CI installs it
and sets `REQUIRE_MOSQUITTO`, which makes that a failure.

## Not tested on a console yet

Everything here builds and its logic is host-tested, but the IPC server, the
start without a reboot from PlayGuard (`pm:shell`), TLS, the sending of a
waiting backup (to a pinned key too) and the share of the
`pctl:a` service with the HOME menu's PIN prompt still have to be tried on
hardware.

## License

GPLv3 (see [`../../LICENSE`](../LICENSE)).
