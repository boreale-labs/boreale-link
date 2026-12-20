# Console probe

A small text-only homebrew that asks a console which of the system services the
Boréale homebrews use it lets a program reach, and writes the answers to a log
on the SD card. It is a development tool, not a release: nothing here is
installed by an app, and it has no screen of its own on the Switch 2.

It is **read only**. It opens and closes service sessions and calls read
commands that PlayGuard already makes; it sends no setter, no PIN, no NAND
write, and logs no serial number, account name or PIN.

## What it checks

| Id | What | How |
|---|---|---|
| T0 | The context: firmware, product model, tick frequency, which folders the SD card has, how the program was started, kaiHEN's own session on a Switch 2 | `setsys`, `env`, the SD, `libkaihen` |
| T1 | Which services a session opens on (`pctl:*`, `pdm:qry`, `ns:am2`, `set:sys`, `psm`, `time:*`, `nifm:*`, `bsd:*`, `ssl`, …) and the verdict `GO`, `PARTIAL` or `NO-GO` | `smGetService`, then close |
| T2 | The parental controls' read commands, raw (result code and bytes) | `pctl_dump` |
| T3 | The newest entries of the play log | `pdm:qry` |
| T4 | The play timer: limit, remaining time, state (set a limit first, in the Parental Controls app or on the console) | `pctl_play_timer_query`, `pctl_play_timer_sample` |
| T11 | Which build ran (`switch1` or `switch2`) and how it was started | the log's first lines |
| T12 | Cores, priorities, memory, the largest block it can allocate | `svcGetInfo`, `svcGetThread*`, `malloc` |
| T13 | The applet type; focus and operation mode while it is open, for 45 s (press HOME, sleep and wake, dock or undock) | `applet*` |
| T17 | Which game is running, by every source an NRO can ask: `pm:dmnt`, `pm:info`, `ro:dmnt` (the plugin route to the game, Switch 2), the play log; verdict `AGREE`, `DIFFER`, `ONLY-ONE` or `NONE`. kaiHEN's `pluginRunningApplication()` is a plugin-runtime call and is not linked here: the plugin lot measures it | `pmdmnt`, `pminfo`, `kaihenGetApplicationProcess`, `pdm:qry` |
| T18 | Ten harmless read-only supervisor calls, each tried once, beside the list kaiHEN gives `nx-ovlloader`'s process (an NRO's view, not a plugin's) | `svc*` |
| T19 | `/kaihen/plugin-status.txt` line by line (running, not listed, not started), the plugins HEN publishes and runs, the folders in `/kaihen/plugins` | the SD, `henGetPlugin*` |
| T14 | The first installed applications: id, NACP name and flags | `ns:am2`, `nsGetApplicationControlData` |

### Running T17 and T19

None of these trials has been run on a Switch 2 yet. For **T17**, start the probe
from the album (or from a game that loads NROs) with a game suspended behind it,
then again from the Home menu: the two runs say whether the sources agree and
what each says when no game is open. For **T19**, to see a failure line, put an empty (so truncated) `probe-bad.nso` in `/kaihen/plugins/probe-bad/`, restart the console, run the probe, then delete the folder.

## The log

`sdmc:/config/boreale/probe/probe-<switch1|switch2>.log`, one line per call, a
time in milliseconds and a level letter in front (`E` error, `W` warning, `I` info, `D` debug, `V` verbose; T17 to T19 use all five), written and flushed line by line: a freeze or a
reboot leaves the log up to the call that caused it (the last `begin Tn` with no
`end Tn`). The run before is kept as `….previous.log`. Result codes are given
as the raw value and as the number the system shows (`0x00000E15 (2021-0007)`).

## Build

Two builds of the same source, from devkitPro's image; the Switch 2 build needs
[ounce-devkit](https://github.com/ouncebrew/ounce-devkit) installed on top.
boreale-kit sits beside this repository (or `KIT=` points at its `source/`),
as for the agent.

```sh
make -C probe                        # out/boreale-probe.nro          (libnx)
make -C probe PLATFORM=switch2       # out/boreale-probe-switch2.nro  (libounce)
```

CI builds both and keeps the `.nro` files as the `boreale-probe-switch` and
`boreale-probe-switch2` artifacts. The pure part (the line writer, the result
code names, the verdict) is `source/probe_text.c`, tested on the host
(`tests/probe`).
