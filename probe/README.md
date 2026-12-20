# Console probe

A small homebrew that asks a console which of the system services the Boréale
homebrews use it lets a program reach, and writes the answers to a log and a
short report on the SD card. It opens on a list of the trials, each with a box
to tick, shows the results as they come in and ends on a summary. It is a
development tool, not a release: nothing here is installed by an app.

It is **read only**, with one exception: T20 and T21 (below) light the HOME
button of the paired controllers and block HOME for a few seconds, and always
undo it. They are never ticked by default, and the screen asks before it ticks
one. Otherwise it opens and closes service sessions and calls read commands
that PlayGuard already makes; it sends no PIN and no NAND write, and logs no
serial number, account name or PIN.

## The screen

Copy `boreale-probe.nro` (Switch) or `boreale-probe-switch2.nro` (Switch 2) to
`/switch/` and start it from the album (or, on a Switch 2, from a game that
loads NROs).

```
Boreale console probe 0.1.0 (switch)
Pick what to run, then press +. Nothing is installed or changed by a read.

  [*] T0  Context: firmware, model, SD folders, how it was started
  [x] T1  Services a session opens on, and the verdict GO / NO-GO
  ...
  [ ] T20 HOME-button LED of the paired controllers (you watch it)     !
> [ ] T21 HOME-button block: three windows, you press HOME in each     !
  [ ] T13 Applet type, focus and mode for 45 s (HOME, sleep, dock)     *
```

| Key | List | While it runs | Finished |
|---|---|---|---|
| Up / Down | move | | |
| A | tick or untick (a trial that acts asks first) | | back to the list |
| X | the defaults | | |
| Y | every read (T13 included), or back to the defaults | | |
| + | run | | quit |
| B or - | quit | skip the trial that is waiting for you (T13, T20, T21) | quit |

`[*]` always runs (T0 writes the log's first lines), `!` acts on the console and
`*` waits for you to press something. The reads of the defaults take about ten
seconds. Each trial's row shows `ok`, `WARN` (a line at warning level: a
service refused, which is an answer, not a fault) or `FAIL` (an error line),
beside the verdict it states (`GO`, `AGREE`, `BLOCKED`, ...) and the newest log
lines below. A skipped trial reads `skip`.

The selection is kept in `sdmc:/config/boreale/probe/probe.conf`: `schema=1`,
`tests=T1,T2,...` (the reads only; a trial that acts is never saved nor read
back), `ui=auto|on|off`, and any key it does not know is written back. A newer
`schema` is read for nothing and never written over. **Without a screen**
(`ui=off`, or a Switch 2 start that froze, below) it runs the saved reads and,
only when the file says `acts=T20,T21`, the trials that act: writing that line
is the consent.

**The Switch 2 screen is not proven.** It is libnx's text console, which works
on the Switch 1; under libounce nothing says it draws. The program writes
`ui.state` (`begin` before it touches the screen, `ok` after the first frame,
`done` on a clean exit): when a start leaves `begin`, the next one runs without
the screen on its own, and `ui=on` in `probe.conf` forces it back. A screen that
freezes can be killed from the Home menu; the log and report do not depend on it.

Shape and ergonomics (a list of trials to tick, a confirmation before anything
that writes, a summary at the end, a mark on the SD to recover from a bad
start) follow the Switch homebrew installers' habit, as seen in SeanHeuc's
Civ-Autoloader (its Switch 2 NRO asks, then shows what it will do before it
writes). None of its code or assets is used here.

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
| T18 | Nine harmless read-only supervisor calls, each tried once, beside the list kaiHEN gives `nx-ovlloader`'s process (an NRO's view, not a plugin's) | `svc*` |
| T19 | `/kaihen/plugin-status.txt` line by line (running, not listed, not started), the plugins HEN publishes, the folders in `/kaihen/plugins` | the SD, `henGetPlugin*` |
| T20 | The HOME-button LED of each paired controller: a finite pulse (must stop alone), an endless pulse with a 4 s timeout (the timeout must stop it), then an "off" pattern whatever happened | `hidsysSetNotificationLedPattern`, `…WithTimeout` |
| T21 | Does `appletBeginBlockingHomeButton` make HOME ignored? Three 10 s windows: the block, the short-and-long form, and a control without a block; verdict `BLOCKED`, `NOT-BLOCKED`, `UNKNOWN` or `REFUSED` | `appletBeginBlockingHomeButton*`, focus changes |
| T14 | The first installed applications: id, NACP name and flags | `ns:am2`, `nsGetApplicationControlData` |

### Running T17 and T19

None of these trials has been run on a Switch 2 yet. For **T17**, start the probe
from the album (or from a game that loads NROs) with a game suspended behind it,
then again from the Home menu: the two runs say whether the sources agree and
what each says when no game is open. For **T19**, to see a failure line, put an empty (so truncated) `probe-bad.nso` in `/kaihen/plugins/probe-bad/`, restart the console, run the probe, then delete the folder.

### Running T20 and T21 (HOME-button LED and block)

The probe cannot see the LED or press HOME: it sets, waits and logs, and **you**
note what happened. Run it four ways, and write what you saw (and the log) in
workbench#1048: from the album (applet mode) and from a game that loads NROs
(application mode); on the Switch 1 as the control and on the Switch 2.

- **T20**: have a Joy-Con or a Pro Controller paired. Watch the HOME button's
  light. (a) A soft pulse, two cycles: it must fade up and down and be dark again
  within about six seconds. (b) An endless pulse with a 4 s timeout: it must stop
  by itself near four seconds. The log gives the result of each call for each
  controller; the trial then sends an "off" pattern to all of them, so the light
  cannot stay on after the run (if one does, switch the controller off and on).
- **T21**: during each of the three windows, press HOME (a short press, then a
  long one). The log counts the focus changes of the window. `BLOCKED`: the
  presses did nothing in the block window but moved the focus in the control one.
  `NOT-BLOCKED`: the press went through. `UNKNOWN`: nothing happened even in the
  control window, so nobody pressed, or HOME does not move the focus here. Each
  block is ended in the same function that began it.

Nothing was run on a console when these trials were written (boreale-link, lot
OQ4 of workbench#1190): the build is checked by CI, the behaviour is not.

## The log and the report

`sdmc:/config/boreale/probe/probe-<switch1|switch2>.report.txt` is the short
summary to paste in workbench#1048: one row per trial (state, errors/warnings,
milliseconds, verdict) and the overall result. The detail is the log:

`sdmc:/config/boreale/probe/probe-<switch1|switch2>.log`, one line per call, a
time in milliseconds and a level letter in front (`E` error, `W` warning, `I` info, `D` debug, `V` verbose; T17 to T21 use all five), written and flushed line by line: a freeze or a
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
