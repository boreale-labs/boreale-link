# Reference

What boreale-link holds, file by file, and the rules of the shared files. The [README](../README.md) is the short tour.

## What is in it

| File | What it does |
|---|---|
| `source/mqtt_packet.{h,c}` | MQTT 5.0 and 3.1.1 packets, encoded into and decoded from caller buffers, and topic filters. No I/O. |
| `source/mqtt_client.{h,c}` | A small client over any byte stream (`BlIo`): CONNECT with a last will, PUBLISH (QoS 0, whole or in pieces), SUBSCRIBE, keep-alive. |
| `source/bl_session.{h,c}` | One session with the broker: the last will `offline` and `online` on `<base>/availability`, the fallback from 5.0 to 3.1.1, the pause between attempts (5 s doubling up to 5 min), a console that slept past the keep-alive, publishing under `<base>`. |
| `source/bl_net.{h,c}` | The plain TCP stream (POSIX sockets: libnx on the Switch, the host's elsewhere) and a monotonic clock. |
| `source/bl_tls.{h,c}` | The stream over TLS through the console's `ssl` service, with an optional private certificate authority. Switch only; a wait that runs out reads as nothing yet, not as a closed connection. Host-tested with the service faked (`tests/tls`). |
| `source/bl_json.{h,c}` | A JSON writer into a fixed buffer. |
| `source/bl_kv.{h,c}` | The flat files' reader: `key=value`, one per line, `#` comments; their `schema` and the round trip of the keys a version does not know. |
| `source/bl_link_conf.{h,c}` | `sd:/config/boreale/link.conf`, the broker's settings every homebrew of the console shares: host, port, TLS, MQTT version, credentials, the console's id and name, the topic and discovery prefixes. |
| `source/bl_console_id.{h,c}` | The console's id made from the NAND instead of drawn at random: the first 4 bytes of SHA-256 over a tag and set:sys `GetMiiAuthorId` (the 16 bytes the console made at setup), 8 lower-case hex digits like before. Says which id wins (the NAND's, or the stored one when set:sys cannot be read) and the former id to publish. Pure, host-tested (`tests/console_id`). |
| `source/bl_jread.{h,c}` | A JSON reader without allocation: the text cut into tokens kept in the caller's array, strings unescaped, the members a version does not know copied as written. |
| `source/bl_notices.{h,c}` | `sd:/config/boreale/notices/<module>.json`, the shared bell: each homebrew's notices (to do, going on, failed, for information), already written in the console's language, each with a route that opens its homebrew at a screen (`--open=<route>`). |
| `source/bl_updates.{h,c}` | `sd:/config/boreale/updates.conf`, the newest release of each homebrew as the last update check found it: one homebrew checks for all, at most once a day. |
| `source/bl_latest.{h,c}` | `sd:/config/boreale/latest.conf`, what the console runs on as the agent last saw it: the newest Atmosphère, hekate, sys-patch, Nintendo firmware, Home Assistant integration and agent (`agent=`, this library's releases), and how far the network and user clocks are from a time server. Also reads a version out of a release tag, a redirect and switchbrew's table. |
| `source/bl_agent_conf.{h,c}` | `sd:/config/boreale/agent.conf`, the agent's own settings: `check_versions`, `check_clock` (both on by default), `ntp_server`, the journal's `log_level`, `log_max_kb`, `log_keep_files` (`schema` 2), `pulse` (the life marks, on by default) and `notify` (the cards on the screen of a Switch 2, off by default), with setters for a settings screen. |
| `source/bl_trace.{h,c}` | How the transport (net, TLS, MQTT, session, HTTP, NTP) and the console readers write to the caller's journal: `BL_TRACE(level, module, fmt, …)` hands one line to the sink the caller installed (`bl_trace_set`, `bl_trace_level_set`); no sink or a level over the threshold is one integer comparison, before any argument is evaluated. Host-tested (`tests/log`). `bl_trace_fail_level` says a failure that keeps coming back once, `bl_trace_sm_hint` what a refusal of the service manager means. |
| `source/bl_log.{h,c}` | The journal's line format (`HH:MM:SS.mmm L module text`) and its reader (older lines still read), the levels and the zero-cost test before formatting, the write buffer, and the size-rotated file (`agent.log`, `.1` … `.N`). Host-tested (`tests/log`). |
| `source/bl_redact.{h,c}` | What names the console or its network, kept out of a journal: the broker's address and the console's ids (given by the caller, the ones before too), and any IPv4, IPv6, MAC or local-network name, replaced by the marks of boreale-kit's report filter (`<broker>`, `<id>`, `<lan-ip>`, `<ip>`, `<mac>`, `<lan-host>`). Host-tested (`tests/redact`). |
| `source/bl_http.{h,c}` | One HTTP/1.0 exchange over a `BlIo` (plain or TLS): status, `Location`, `ETag`, `Date`, the body in pieces. `bl_http_fetch` adds the network rules: every wait bounded (`timeout_ms`, and `total_ms` for the whole exchange), a connection that fails to open or is lost before a status line replaced `retries` times after `retry_wait_ms` (3 s), never after an answer and never handing a body twice, and `if_none_match` for a conditional request (a 304 has no body). A request may also carry a method, headers of its own and a body read in pieces through the caller's buffer (from a file, say): it is never tried again, and an answer sent before the end of the body is read. Over TLS a write has no time limit of its own (the `ssl` service writes in blocking mode). Host-tested (`tests/http`, `tests/lantern`). |
| `source/bl_sign.{h,c}` | What a request to a Lantern server carries: `Authorization`, `Content-Digest` and the signature of the device key (Lantern SPEC.md § 5.4), a server's address taken apart and its `Date` read. Text only: the SHA-256 and the Ed25519 are the caller's. Host-tested against the specification's vectors (`tests/lantern`). |
| `modules/lantern/lantern_request.{h,c}` | One request to a Lantern server for the agent: the handshake's GET or a backup's POST (§ 9.5), signed with the seed `lantern.json` holds (Monocypher, `third_party/monocypher`), over a stream the caller gives. Not part of the library. Host-tested (`tests/lantern`). |
| `modules/lantern/lantern_pin.{h,c}` | TLS to a server whose key the person pinned (§ 5.3), with mbedTLS: the SHA-256 of the certificate's `SubjectPublicKeyInfo` is compared right after the handshake, and another key is closed on before a byte of a request. Authority, name and dates are not looked at. The console's `ssl` service cannot do it: it gives no certificate once its authority check is off. Not on a Switch 2 yet. Not part of the library. Host-tested against the specification's vectors and a real TLS server (`tests/pin`). |
| `source/bl_hosver.{h,c}` | `bl_hosver_sync()`: raises the firmware version that libnx gates service commands on to set:sys's when the loader gave less (an NRO on the Switch 2 is told 20.0.0 while set:sys says 23.0.1). A homebrew calls it once at startup, before its first service command; the agent and the probe do the same inline. Bit 31 (Atmosphère) is kept, never lowered. Host-tested (`tests/hosver`). |
| `source/bl_awake.{h,c}` | The time the console slept through, seen as late rounds of a ticker thread (the agent's watchdog): a read's duration leaves it out, so a service call blocked around a sleep is not counted as a hang. A call blocked by a sleep the ticker did not see (threads kept running) is said too (`bl_awake_unseen`), and `bl_awake_unexplained` gives what no sleep explains: only that counts as a slow read. Host-tested (`tests/awake`). |
| `source/bl_pulse.{h,c}` | The agent's life marks, to date a console that froze: when a short line is due (at the start, at a wake seen as a late round, when the link comes up or goes down, every 5 s in the two minutes after a start or a wake, then every minute) and the line itself, made of times, counts and the caller's fixed words. Host-tested (`tests/pulse`). |
| `source/bl_ntp.{h,c}` | One SNTP sample over UDP, read-only (the packet's checks are plain C). |
| `source/bl_prefs.{h,c}` | `sd:/config/boreale/prefs.conf`, the look the homebrews share (language, theme, text size, effects, density): each follows it by default and may keep its own. |
| `source/bl_cache.{h,c}` | `sd:/config/boreale/cache/`, the games' icons and names read from the console, shared by the homebrews: one rule for emptying it (the console language changed, the icons over their bounds). |
| `source/bl_app.{h,c}` | `sd:/config/boreale/apps/<module>.conf`, the registry of the Boréale homebrews installed: each writes its own file when it starts (name, version, `.nro`, icon, releases, `publish`). The file is also what unlocks the homebrew's module in the agent (`bl_app_unlocks()`). |
| `source/bl_grants.{h,c}` | Who may use the relay: the parent's grants (`relay-grants.json`) and the apps waiting (`relay-requests.json`), shared by the agent and the screen that asks. See [Who may relay](#who-may-relay). Host-tested (`tests/agent`). |
| `agent/` | The shared agent sysmodule: the remote link's background process (`bl:link` relay, `pg:agent`), built with boreale-kit's `source/core` next to this library (from an app, or by this repository's CI and releases at `agent/KIT_REF`); a release carries `boreale-link.zip` and its manifest. See [`agent/README.md`](../agent/README.md). |
| `modules/playguard/sync/sync_rules.{h,c}` | The play timer's local rules, applied by the agent without the remote link: `nand/<system>/rules.json` (the week the parent set, and its `breaks`), the effective week never above it, what to write and what the agent last wrote (`rules_state.txt`). An order that gives limits while the rules are on is kept there as the parent's week (`sync_exec`'s `take_days`), else the next reading would undo it. Pure, host-tested (`tests/rules`); the agent reads and writes the console around it. |
| `modules/playguard/sync/sync_breaks.{h,c}` | The eye-care pauses: after I minutes of play in a row the day's limit is armed as an alarm at the end of the block; a pause (the play time standing still for P minutes) or playing on starts the next one. The same rule as PlayGuard's `break_logic`. Pure, host-tested (`tests/breaks`). |
| `modules/playguard/sync/sync_seen.{h,c}` | When PlayGuard last opened and closed, as the agent saw its sessions (`app_seen.txt`, `schema` 1). Pure, host-tested (`tests/seen`). |
| `modules/playguard/sync/sync_week.{h,c}` | The weekly play budget's rule: local dates, the day ledger (`week_ledger.txt`, `schema` 1) and the week to hold from the budget, what was played and the days to come. Pure, host-tested (`tests/week`); used by `sync_rules`. |
| `modules/playguard/sync/sync_cards.{h,c}` | What the cards on the screen of a Switch 2 say and when: time left warning, time added today, limit reached or bedtime (only when the console's own alarm is off), from the agent's state readings and notices. Their words come from `sd:/config/boreale/agent-cards.txt` (`schema` 1, written by PlayGuard in the console's language; English without it). Pure, host-tested (`tests/cards`); the agent shows them (`agent/source/agent_cards.c`). |
| `modules/playguard/sync/sync_group.{h,c}` | The consoles linked to this one, on the same broker: `nand/<system>/group.json` (`schema` 1, PlayGuard's list of members, a newer one read as absent and never written over, unknown keys and members kept), the console's card on `<base>/playguard/group`, the link asked for and confirmed on both consoles, the other consoles as their cards, state and availability tell them, and `sync/group_view.json` for PlayGuard. Pure, host-tested (`tests/group`, and `tests/engine` for the topics). See [The linked consoles](#the-linked-consoles). |
| `modules/playguard/sync/sync_group_activity.{h,c}` | The play time the linked consoles give each other: the other console's finished days, today's activity and names read from the broker, its older days asked for (`<base>/playguard/<other>/want`, retained) and answered from PlayGuard's dated history a day a message (`…/days`), as far back as PlayGuard chose in `group_history.json` (a date, everything, or nothing), kept apart in `nand/<system>/sync/peers/<console>/` (`activity-daily` year files and an index, `schema` 1) and erased on unlinking. Host-tested (`tests/group_activity`). See [The play time of the linked consoles](#the-play-time-of-the-linked-consoles). |
| `modules/playguard/sync/sync_people.{h,c}` | Who plays on the linked consoles: which account of one is the same person as which of another (`people.json`, `schema` 1, written by PlayGuard), published on `<base>/playguard/people` and taken from a linked console when newer. Host-tested (`tests/people`). See [Who plays on the linked consoles](#who-plays-on-the-linked-consoles). |
| `modules/playguard/sync/sync_time.{h,c}` | The play-time settings linked consoles keep the same (the limit of each day, the weekly limit, the breaks, the bedtime): what a console tells in its card under `time`, with a revision; the last change is taken by all, the asker's at the link, the stricter of each on two changes made at once; the record `sync/time_state.json`. Pure, host-tested (`tests/time`). See [The play-time settings of a group](#the-play-time-settings-of-a-group). |
| `modules/playguard/sync/sync_common.{h,c}` | The play time a group shares in a day: what the day's limit, the same on every linked console, leaves this console (the others' play time, the offline buffer of a console away, a console alone), handed to the local rules as today's ceiling; the document on `<base>/playguard/common` and in `sync/common.json`, the agent's record `sync/common_state.txt`. See [The time the group shares](#the-time-the-group-shares). |
| `modules/playguard/sync/sync_ask.{h,c}` | The child's request for more time and the parent's answer: its states, why it cannot be made, expiry, `nand/<system>/sync/time_request.txt` (`schema` 1) and the retained document. Pure, host-tested (`tests/ask`, `tests/engine`). See [Time requests](#time-requests). |
| `modules/playguard/sync/sync_owners.{h,c}` | `nand/<system>/homebrew_owners.json` (`schema` 1, a newer one read as absent), PlayGuard's file of which account plays each homebrew, read by the agent to add their time to that account's (`util/playlog.h`, `playlog_owner_days`: never a launch in which the console opened an account). Never written. Pure, host-tested (`tests/owners`). |
| `modules/playguard/` | PlayGuard's module of the agent, and the C service layer PlayGuard's app shares with it: `core/` (parental controls, play time and log, recovery marker), `sync/` (the remote link's documents, orders and discovery), `util/` (the play log). Not part of the library: only an app that carries PlayGuard's module builds it. |

## Using it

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

The session calls back to subscribe once connected, and hands every message
the subscriptions bring to the caller's `on_message`.

## The `key=value` files

A file that several versions of a homebrew read and write (its settings,
`config/boreale/`'s shared files) says its format in a `schema=N` line, a
whole number that goes up when a key changes meaning (a key added keeps
it). `bl_kv` gives each homebrew the same rule:

- `bl_kv_schema()`, or `BlKvFile.schema` after `bl_kv_read()`: the file's
  schema, `1` without the line (the files written before it), `0` when it
  is not a number.
- A file of a newer schema is read for the keys the homebrew knows, and
  never written over: `bl_kv_may_rewrite(&f, MY_SCHEMA)` is false. The
  homebrew works with what it read, in memory.
- Rewriting keeps the keys the homebrew does not know: its callback hands
  them to `bl_kv_keep()`, which copies them into a buffer the caller gives,
  and `bl_kv_write_kept()` appends them, as read, after the caller's own
  keys.
- A line the reader cannot take (a key of 48 bytes or more, a value of 512
  or more) is skipped, and counted: `bl_kv_each()` returns the count,
  `BlKvFile.skipped` keeps it. A file with a line skipped, or with more
  unknown keys than the buffer holds (`BlKvFile.overflow`), is not written
  over either: writing it would lose them.

`bl_kv.h` has the whole pattern, in a few lines.

## The shared broker settings

`sd:/config/boreale/link.conf` (`bl_link_conf`) holds what every homebrew
needs to reach the broker and to say which console it is: the broker's
host and port, TLS and its certificate authority (`config/boreale/ca.pem`
by convention), the MQTT version, the credentials (or `allow_anonymous`),
the console's id (8 lower-case hex digits) and name, and the
topic and discovery prefixes (`boreale`, `homeassistant`). It is set once,
from the screen of the homebrew that offers one (PlayGuard's *Remote
access*), and read by the others and their sysmodules; each homebrew keeps
its own keys (what it publishes, how it takes orders) in its own file.
Being a `bl_kv` file with a `schema`, a homebrew of another version keeps
the keys it does not know when it writes it, and never writes over a file
of a newer schema.

**The sealed password.** `password_box=` holds the password sealed for this
console (`v1:…`, the format of boreale-kit's `util/secret_box` under the
shared id, with `device_key_of(BOREALE_KEY)`), and the file is then `schema`
2 with an empty `password=`. A copy of the card, a zip or a report holds no
password. **It is not a full protection:** a homebrew written for it derives
the same key and opens the box.

| In the file | `bl_link_conf_password()` | What happens |
|---|---|---|
| `password=` | `Clear` | Read as ever; the file stays `schema` 1 until an app seals it |
| `password_box=`, opened | `Sealed` | `bl_link_conf_unlock()` puts it in `password` |
| `password_box=`, not opened | `Locked` | Another console's card, a damaged box, no key, a Switch 2: the person types it again; a rewrite keeps the box, so the card still works back home |
| both | `Clear` | The typed one wins, and the box goes |

A program that does not know `password_box` reads no password and, the file
being `schema` 2, cannot write one back. So **the agent never writes
`link.conf`**, and an app seals (`bl_link_conf_seal()`, which opens the box
again and compares before taking it) only when all of this holds:

- the console is not a Switch 2 (the key was never tried there);
- every homebrew of `apps/` whose `.nro` is there says `reads_sealed`
  ([the registry](#the-registry-of-the-homebrews-installed));
- no agent is installed, or the running one answers `AgentCmd_SealedLink`
  (20) with 1. An installed agent that is not running cannot answer: nothing
  is sealed then.

A program that offers to install an older agent over a sealed file writes the
password back in clear first (`bl_link_conf_set_password()`), or the older
agent has none. A program that reads `link.conf` without unlocking it (another
author's) gets no password.

**A broker without TLS.** Anyone on the way reads the password, and can then
write orders. The person is warned and accepts it for one address:
`clear_broker=host:port` (`bl_link_conf_accept_clear()`,
`bl_link_conf_clear_accepted()`, `bl_link_conf_forget_clear()`). `schema` does
not change. Another host or port, or TLS turned on, drops the line at the next
write, so it asks again. It records the answer and blocks nothing: a broker
already set without TLS keeps working.

**Local or public** (`bl_address`): 10/8, 172.16/12, 192.168/16, 100.64/10,
fc00::/7, fe80::/10 and loopback are local, as for plain HTTP in Lantern
(SPEC.md § 2.6). `bl_net_io_local()` judges the address a connection was made
to; `bl_net_host_local()` what a name resolves to, for a screen that warns
before connecting.

**A public broker without TLS** (judged at each connection,
`sync_engine_guarded()`): what comes from it is confirmed on the console.

- `auto` is taken as `ask` (`sync_conf_policy()`, also what the state document
  says). An order PlayGuard is handed has `AgentOrder.confirm` set; the agent
  hands it only to a PlayGuard that said `AgentCmd_ConfirmsOrders` (21, one
  byte 1). With an older one it waits, retained, under `auto`.
- A one-shot order expires even with `order_ttl_min=0` (30 minutes then), and
  an order done is not taken again before it would have expired.
- The linked consoles' documents are not taken: nobody can confirm them.
- Another author's app gets an order only if it opened with
  `BL_RELAY_FEATURE_CONFIRMS`, and then with `confirm` set.

A host of `sync_engine` other than the agent carries orders out under its own
copy of the settings: it sets that copy's `guarded` from
`sync_engine_guarded()` and reads `sync_conf_policy()`, never `policy`.

**The console's id.** `console_id` is what the first homebrew drew at random.
A fresh SD card or a wiped `config/` lost it and the console came back to Home
Assistant as a second device, so the agent no longer takes it as is
(`bl_console_id`): the id it goes by is made from the NAND, the first 4 bytes of
SHA-256 over `boreale/console-id/1`, a NUL and set:sys `GetMiiAuthorId` (16
random bytes the console made at setup and keeps in its system save; PRODINFO's
serial is not used, it is blank or backed up on many consoles). The author id
never leaves the console, only that truncated hash does. It has the same shape
as before, so topics, client ids and discovery keep their form. `link.conf` is
not rewritten: when its `console_id` differs from the NAND's, it is published as
the *former* id (system document, `identity.former_id`, with `identity.id_source`
`nand`; on an emuMMC the same device id as before, first digit flipped) so that
Home Assistant can attach the console it knew. When set:sys cannot be read the
stored id stays (`id_source` `stored`) and the Warn line says so. A console
whose SD card was copied to another one reads the first one's id as its former
id: Home Assistant asks before it merges anything.

## The "time's up" screen and the bedtime

With a bedtime set, a limit write that gives time back does not close the
console's "time's up" screen: the timer stays off after the lock
(`sync_exec_resume_timer()` starts it again), and the screen stays all the
same (PlayGuard#867). Turning the bedtime off and setting it again closes it
(seen on two consoles; why is not known).

`sync_exec_close_screen()` does that, and `sync_exec()` calls it after a
limit write that found the console restricted (1455) when the caller gives
`bedtime`, `save_bedtime`, `wait_ms` and the local time in its context. It
does so only when the console is no longer restricted, today has a bedtime
and the time is not within its hours (nor 2 minutes before): record, bedtime
off, 5 s, bedtime on. Each write unlocks, writes, locks again and is read
back.

A host that cannot block for 5 s (PlayGuard) calls `sync_exec_bedtime_off()`,
then `sync_exec_restore_bedtime()` `SYNC_SCREEN_WAIT_MS` later.

The record is `sync/bedtime_off.txt` of the system's folder, written before
the bedtime is turned off, shared by the agent and PlayGuard:

```
schema=1
bedtime=2,21,0,6,0     weekday (0 = Sunday), start hour and minute, end hour and minute
```

`sync_exec_restore_bedtime()` sets a recorded bedtime again after a restart,
a crash or a refused write: the agent calls it at start and every 30 s while
the record is there, and `sync_exec()` before an order. A bedtime already on
that day, set since, is kept. A file of a newer schema is left alone, and
the bedtime is then not turned off at all.

## The registry of the homebrews installed

`link_sealed=<version>` (`BlApp.reads_sealed`) is how a homebrew says it reads
a sealed password of `link.conf`: it counts only while it names the file's own
`version`, so an older version installed over it, which keeps the line, does
not inherit it.

Each Boréale homebrew writes `sd:/config/boreale/apps/<module>.conf`
(`bl_app`) when it starts, `<module>` being its topics' level
(`playguard`, `playshelf`, which becomes `pulka`): its name, its version, where its `.nro` is and
its icon (paths under the SD card's root; no icon: the `.nro`'s own), and
the GitHub repository of its releases. It writes only when something
changed, so the SD card is not written at each start. The others list the
directory (`bl_app_module_of()` on each name) to know who is there: the
shared bell's sections, a screen that lists and launches them, the update
check made for all of them. A `bl_kv` file with a `schema`, like
`link.conf`.

## The shared bell

Each homebrew (or its sysmodule) writes its notices to
`sd:/config/boreale/notices/<module>.json` (`bl_notices`) and reads the
others', so that its bell shows its own first, then a section per other
homebrew. A notice has an id, a level (`todo`, `progress`, `error`,
`info`), a title and a detail already written in the console's language
(with that language: one in another is not shown until its homebrew writes
it again), an optional progress, when it was updated and when it expires,
and a route. A click on another homebrew's notice starts it with
`envSetNextLoad()` and the arguments `bl_open_args()` makes
(`sdmc:/<nro> --open=<route>`); each homebrew reads its route with
`bl_open_route()` at start-up, and an unknown route opens its home. A
notice carries no action, only where to go: nothing of one homebrew runs in
another. A progress is written again every 5 % or every 30 s
(`bl_notice_progress_due()`), to spare the SD card. The file follows the
`schema` rule of the shared files, the members a version does not know
included (`bl_jread`, a JSON reader without allocation, copies them as
written).

## The shared cache of icons and names

What one homebrew read of a game from the console (ns' control data: its
icon, its name in the console's language), the others find at once in
`sd:/config/boreale/cache/` (`bl_cache`): `icons/<title ID>.jpg`, one JPEG
a game, `names.txt`, one `<title ID>=<name>` line a game, and `cache.conf`,
the console language they are in. Whoever opens it with another language,
or finds the icons over their bounds (16 MiB, 1024 files) or `names.txt`
over 512 KB, empties it, and the homebrews read again what they need. The
files are written aside and renamed; `cache.conf` and `names.txt` follow the
`schema` rule (a newer one leaves the cache alone). The agent sysmodule
streams an icon from `bl_cache_icon_path()`. `bl_cache_forget()` drops
the icon and the name of games that came, went or changed under the same ID
(a forwarder installed over another, or deleted): the next reader asks the
console again.

## The shared look

`sd:/config/boreale/prefs.conf` (`bl_prefs`) holds the look the homebrews
share: the language, the theme, the text size, the effects and the density,
in the homebrews' own words (Aurore's Cadran), each key only once one of
them has set it. Each homebrew follows a shared value by default and may
keep one of its own instead (its own settings say which); whichever changes
a shared value writes it here, and the others take it when they next start.
A `bl_kv` file with a `schema`, like `link.conf`.

## What the agent checks

`sd:/config/boreale/agent.conf` (`bl_agent_conf`) lets the agent ask the network
for more than its broker. Both checks are on by default (no file, or a key missing): the version check reads the release pages twice a day, the clock check makes one SNTP request a day; a key set to `0` turns one off. The Switch 2 plugin reads `check_versions` as off and empties the versions of `latest.conf` (`bl_latest_forget_versions`). An `agent.conf` that already says `check_versions=0` keeps it off, nothing rewrites it: set it to `1` (a homebrew's settings screen does it through `bl_agent_conf_set_*`). It only reads: the agent never sets a clock, which would reset the play time.

```
schema=2
check_versions=1         the newest Atmosphère, hekate, sys-patch, firmware and boreale-ha, every 12 h (default)
check_clock=1            the console's clocks against a time server, every 24 h (default)
ntp_server=pool.ntp.org   the server for the clock check
log_level=info           the agent's journal: error, warn, info (default), debug or verbose
log_max_kb=512           agent.log's size before it rotates (256-2048)
log_keep_files=3         rotated files kept, agent.log.1 … .N (1-10)
pulse=1                  life marks in agent-pulse.log, to date a freeze (default; 0 stops them)
notify=0                 cards on the screen of a Switch 2 (default: none; 1 shows them)
```

### The cards' words

`sd:/config/boreale/agent-cards.txt` holds what the cards say, a `bl_kv` file
that PlayGuard writes in the console's language. A key missing or empty keeps
the English words, and so does a file with a newer `schema`, which the agent
never rewrites. `{}` stands for the minutes.

```
schema=1
warning_title=Play time
warning={} min left today
added_title=Play time
added={} more min today
blocked_title=Play time
limit=Today's play time is over
bedtime=It is bedtime
```

### The agent's journal

`sd:/config/boreale/agent.log` holds the agent's journal, one record per line
(`bl_log`): `10:42:07.315 I link started (<broker>:8883, tls)`, the time of day to the
millisecond, the level (E, W, I, D, V), a short module (`net`, `tls`, `mqtt`,
`link`, `sync`, `ipc`, `order`, `pctl`, `pdm`, `read`, `rules`, `week`, `breaks`,
`clock`, `check`, `sd`…) and the text. Each level has its job: Error is a
failure the user must know about, Warn a degraded step that goes on, Info a
state change a person reads (link up or down, an order and its outcome, a new
day, a limit written), Debug the steps and what they cost (durations, sizes,
status and error codes, the state before and after, every console read and
write), Verbose every exchange (packets, bytes, each file read, each IPC
command, the timer's raw values). Debug and Verbose are offered by a homebrew
only in its developer mode. The level is tested before a line is formatted, so Debug costs
nothing while the level is Info or Error. The lines are written to the card in
groups (every 3 s at most), the file rotates at `log_max_kb` and keeps
`log_keep_files` older ones; the agent reads the level and the limits again
when `agent.conf` changes, within 10 s. A `schema` 1 file reads with the
defaults and is written as `schema` 2 on the next save. The last 150 lines
(cut at 160 characters) are also what PlayGuard reads over IPC.

The broker's address and the console's id are never written, at any level:
every line goes through `bl_redact` before it reaches the card or the IPC, and
says `<broker>` and `<id>` instead, with the marks a report sent from a
homebrew has. The port, TLS or not, the topics, the durations and the error
codes stay. A journal written by an older agent keeps its lines until it
rotates out; a homebrew hides them when it sends a report.

### The agent's life marks

`sd:/config/boreale/agent-pulse.log` (`bl_pulse`) answers one question after a
console froze: when did the agent last run, and what did it see then. The
journal cannot: it is written by the loop, in groups, and a quiet agent at
Info writes nothing for hours. A thread of its own appends one short line,
straight to the card:

```
2026-12-24 14:40:27 beat  wakes=11 awake=20s link=up loop=0s "waiting" read=idle
2026-12-24 14:43:10 wake  wakes=12 slept=158s link=down loop=163s "waiting" read=idle
2026-12-24 14:43:15 link  wakes=12 awake=5s link=up loop=0s "the link (network)" read=idle
2026-12-24 14:43:20 beat  wakes=12 awake=10s link=up loop=1s "the link (network)" read=4s "omm"
```

The local date and time, why the line was written (`start`, `wake`, `link`,
`beat`), the wakes seen since the agent started, how long the console slept
(`wake`) or has been up since its start or last wake, the link, how long ago
the loop last turned and where it is, and the console read under way with its
age (`idle`: none). A line is written at the start, at each wake, when the
link comes up or goes down, every 5 s in the two minutes after a start or a
wake (a console woken in its sleep is up for under a minute), then once a
minute. Nothing is written while the console sleeps: the threads are stopped.
The file rotates at 256 KB and keeps one older file (`agent-pulse.log.1`):
several days of sleeps and wakes. `pulse=0` in `agent.conf` stops the marks
within 10 s. The lines hold times, counts and the agent's fixed words only,
and go through `bl_redact` like the journal's.

What it tells, and what it cannot. The agent does not register with the
system's power management (`psc`), on purpose: a registered module that is
slow to answer holds the sleep back, and the agent must never be able to. So
it is not told that a sleep is coming; it sees a sleep only once it is over,
as a round that came late. Reading the last lines after a freeze:

- the last line is a `beat` far from any wake, the link up, the loop turning:
  the console stopped while it was in use, within the minute that follows;
- the last lines are the 5 s beats after a `wake`: the console stopped less
  than 5 s after the last one, awake or on its way back to sleep. The lines
  of the earlier, healthy sleeps in the same file say how long this console
  usually stays up after such a wake, and whether the link drops first: a
  last line that looks like theirs points to the sleep itself, one that stops
  short of them to the time awake;
- a freeze on the way to sleep, during the sleep, or at a wake before the
  threads run again all leave the same last line. Telling them apart needs a
  mark written before the sleep, which only a `psc` registration gives.

In the journal, the wake's line carries the date as well (the other lines
have the time of day only): `the console slept for 158 s and woke on
2026-12-24 14:43:10`.

The agent's checks thread reads the release pages (`github.com/<repo>/releases/latest`
redirects to the newest tag: no API, no rate limit) and switchbrew's
`System_Versions` table over TLS, and one SNTP sample over UDP. A failure keeps
what was known and tries again after 10 minutes, doubling up to 2 hours. The
result is `sd:/config/boreale/latest.conf` (`bl_latest`, a `bl_kv` file with a
`schema`), read by the homebrews, and the `latest` and `clock` objects of the
`system` document for Home Assistant. The newest agent (`latest.agent`) compares
with the one running only when `versions.agent_source` is `boreale-link`:
[the agent's README](../agent/README.md#which-agent-runs-and-whether-there-is-a-newer-one)
has the whole contract. `clock_network` and `clock_user` are the
seconds the console's clock is ahead of the server's (negative: behind), to the
second, which is all SNTP's whole seconds give. A clock that cannot be read is
published null (`network_drift_s`, `user_drift_s`) with its Result in
`network_error` / `user_error` (`clock_network_rc`, `clock_user_rc` in
`latest.conf`), and the other clock is published all the same. The checks need the network the
link starts: they wait while the link is off.

## The linked consoles

A household's consoles on the same broker can form a **group**: the base of
what they share (a common play limit, then their settings and their
activity). `sync_group` is the group itself; the play time it shares is
`sync_common`, further down, and the play time its consoles give each other
is [after it](#the-play-time-of-the-linked-consoles). A broker is the least a group needs; Home Assistant is optional and reads the
same documents.

**The list.** Each console keeps its own list of members in
`sd:/config/boreale/playguard/nand/<system>/group.json`, written by PlayGuard behind
the parental PIN:

```json
{"schema":1,"id":"7f3a9c21","rev":4,"offline_cap_min":15,
 "sync":["limits"],"members":[{"id":"1a2b3c4d","state":"linked"}]}
```

| Key | Meaning |
|---|---|
| `id` | The group's id, 1 to 16 of `[0-9a-z_-]`, made by the console that asked first. |
| `rev` | The revision of the group's own settings (`offline_cap_min`, `reserved_min`, `extra_min` and `extra_date`, `sync`). The highest among the linked members is taken by the others; equal revisions change nothing. |
| `offline_cap_min` | The **offline buffer**, 0 to 1440 minutes: what a console that lost the others may still play of the day's limit, set aside for it on the others meanwhile. Absent: 15 (`null` on the card). |
| `reserved_min` | The part of the day's limit kept for a console that never comes online and has its own fixed limit, 0 to 1440 minutes; 0 or absent: none. |
| `extra_min`, `extra_date` | **Extra time for the whole group** on one day: 1 to 1440 minutes and the day (`YYYY-MM-DD`, as the console that gave it tells it). That day the group shares that much more, counted once whichever console plays it. Absent, or of another day: none (`0` and `null` on the card). |
| `sync` | The categories of settings kept the same, as words (`[a-z0-9_-]`, `all` for every one); at most 12, carried as written, known or not. |
| `members` | The **other** consoles, by console id, each `asked`, `linked` or `left`. At most 7. |

The file follows the `schema` rule: absent or unreadable is "no group", a
newer schema is "no group" and is never written over, a key or a member this
version does not know is skipped and kept as written when the agent rewrites
the file. One exception: a `quota_min` key, which builds before the first
release wrote (the group then had a daily amount of its own), is dropped when
the file is rewritten; that goes with the release after 0.4.0. It is rewritten to 2048 bytes at most: what grows with the household
(a table of people, an activity) belongs in a file of its own.

**The card.** The agent publishes the list, retained, on
`<base>/playguard/group`, with the console's `name` and `model` (the ones of
the `system` document) and, for a console in a group, its play-time settings
under `time` (below; `null` when it tells none). It is published without a group too (`"id":null`, no
member): that is how the consoles that can be linked are listed, and how a
console that was left learns it. It is at most a few hundred bytes, far below
what a console receives in one packet (8192 bytes; 4096 before the linked
consoles read each other's days). It leaves the broker with
PlayGuard's module.

**A link is confirmed on both consoles.** Nothing is ever taken from another
console's card but the proof that it lists this one:

| On console A | On console B | Result |
|---|---|---|
| lists B as `asked` (`sync_group_ask`) | | B's view shows a `request` |
| | accepts: lists A as `linked` and takes A's group id and settings (`sync_group_accept`) | A's agent turns B into `linked` |
| | unlinks, or refuses the request: `left` (`sync_group_leave`) | A's agent drops its entry; B's `left` entry goes once A's card no longer lists B |

A console that only sits on the broker can never put itself in a group: an
entry exists only where a parent made it. An entry is dropped only on the
word of a card that was read: a console that is away, a card not seen yet, a
card of a newer schema, a broker that lost its retained messages unlink
nothing. With no member left `group.json` is removed. A console linked in one
group leaves it before it accepts another group's request. Unlinking erases
what the other console had told (its state, its availability, its play time).

**What the agent does** (`agent/source/main.c`, every minute, when a card
comes, when PlayGuard closes or asks for a reload): it reads `group.json`,
publishes the card, reads every other console's card
(`<prefix>/+/playguard/group`), and for the **linked** ones their state and
availability (`<prefix>/<id>/playguard/state`, `<prefix>/<id>/availability`):
what each played today, its limit, and whether it is online and since when,
so that a lost member is known and dated; and its play time (further down). It writes `group.json` only to
bring it in line with the cards (`sync_group_settle`), PlayGuard open or not:
a parent who asks on one console and accepts on the other finds the first one
linked without closing PlayGuard there, and `group_view.json` follows within
a second of the other console's card. Two writers share the file, so each
looks before it writes: PlayGuard reads `group.json` again before each of its
writes, then asks for a reload; the agent writes only if the file is still
the one it read at that turn, and otherwise starts again from what PlayGuard
wrote. The filters are optional: a broker whose access list
refuses them keeps the link, and the group sees nobody. A state document
larger than the 8192-byte receive buffer is skipped by the client (a warning
in the journal). The journal shows the last two digits of another console's
id, never the id.

**The view.** What the agent sees is written for PlayGuard to
`sd:/config/boreale/playguard/nand/<system>/sync/group_view.json` (`schema` 1, only
when it changes; removed when there is no group and no other console):

```json
{"schema":1,"console":"0a0a0a0a","id":"7f3a9c21","rev":4,"sync":["limits"],"time":{"rev":7,"days":[60,60,60,60,60,120,120],"week_budget_min":0,"week_first_day":1,"breaks":null,"bedtime":{"on":false}},"active":true,
 "consoles":[{"id":"1a2b3c4d","name":"Bedroom","model":"switch2","status":"linked","online":true,"group":"7f3a9c21","time_rev":7}]}
```

`status` is `seen` (on the broker, nothing between the two), `request` (it
asks, this console has not answered), `waiting` (this console asked),
`linked` or `left`; `group` is the other console's own, what a request would
have this console join; `time` is what this console tells of its play-time
settings and `time_rev` the revision the other console tells of its own
(`null`: none): equal revisions on linked consoles mean the same settings; `online` is only known for a linked
console. A console that refused the link this one asked for has
`"refused":true` while it is only `seen`: until this console asks it again or
it asks itself. The agent keeps that in memory, so a restart forgets it.

**For a consumer.** An application that only links the engine needs nothing
more for the play time of the linked consoles: `SyncHost.peer` receives five
more kinds of document (`SyncPeerDoc_Activity`, `_Day`, `_Names`, `_Want`,
`_Days`) and may pass over them; the agent is what puts them away
(`sync_group_activity.c`, with `sync_week.c` for its dates). `sync_engine.c` now needs `sync_group.c` (and `bl_json.c`,
`bl_jread.c`): a build that lists its sources adds it. `SyncHost` has three more
callbacks, `group` (this console's card), `peer` (what another console
published) and `common` (the common time, below); each may be NULL, and
nothing is then published or subscribed to. A fourth, `people`
(who plays, below), may be NULL too: its topic is then left alone, and
`SyncPeerDoc_People` may be passed over. PlayGuard sets the group's
settings with `sync_group_set_offline_cap` and
`sync_group_set_reserved`, and gives the group extra time with
`sync_group_add_extra` (each a new revision), then `sync_group_rewrite`.
The card and the view carry `extra_min` and `extra_date` beside the other
settings.

### Orders for the group

Home Assistant, or anything that publishes on the broker, sets the group
through **one** of its consoles, on that console's order topics
(`<base>/playguard/<entity>/set`, plain text or the stamped envelope, answered
on `<base>/playguard/event` like every order. An event gives an order's text
back only when the engine reads it, a number out of range included; otherwise
`payload` is `null`):

| Entity | Payload | What it does |
|---|---|---|
| `group_offline_cap` | minutes, 0 to 1440 | The offline buffer. A setting: it may stay retained. |
| `group_add_bonus_time` | minutes, 5 to 180 | Extra time for the whole group today, added to what the day already has (1440 at most). A one-shot: a retained one expires like a console's own extra time. |
| `group_add_bonus_time_15`, `_30`, `_60` | `PRESS` | The same, the amount in the name. |

The agent of the console that gets the order writes it to `group.json` as a
new revision (`sync_group_order`); its card carries it, and every other linked
console takes it at its next look, exactly as it takes a change made in
PlayGuard. So an order is sent to **one** console, whichever is online: sent
to two at once it makes two consoles reach the same revision with different
settings, which is the conflict below (the stricter applies) until an order
or PlayGuard saves the group again. The value the group already has is
`command_applied` and makes no revision.

The extra time is **one amount for the group**, not one per console: with 120
minutes shared, 60 played on each of two consoles and 30 minutes given, each
console may play 30 more, and what one plays of them is no longer there for
the other. It lifts today's limit above the week the parent set on a console
(by at most the extra time), then the group's ceiling holds the total. A
console's own extra time order (`add_bonus_time`), sent to a **linked**
console, is the group's too: it is added to the group's extra time, exactly as
`group_add_bonus_time`. It stays that console's alone when the group has
nothing to add it to (no limit today), when the console is locked (refused,
`console_locked`) or stopped for today by `stop_today` (lifting the stop is
this console's business). Under the policy `ask` it is the group's too when the
PlayGuard that confirms it can do so for the group (below), and is that
console's alone with an older one.

They are orders like the others: refused when the link only publishes
(`policy_off`), without `remote_timer_writes` (`timer_writes_disabled`), in
read-only mode (`read_only`), and out of their bounds (`out_of_range`,
`invalid`). Under `auto` the agent carries them out itself, PlayGuard open or
not. Under the policy `ask` of the console that receives it, the order waits
(`command_waiting`) until a PlayGuard that can confirm it is in front: the
agent hands it over, PlayGuard asks the parent and answers, writing nothing.
Confirmed, the agent carries it out once and the other consoles take the
group's new revision, whatever their own policy; refused (`not_confirmed`) or
expired (`expired`, a press older than the order delay when it is met again),
nothing changes anywhere. An order that would be refused, or that the group
already satisfies, is answered at once without asking. `group.json` is the
agent's to write in every case, with the same care as for the cards: nothing is
written if the file changed since it was read, and the order is then `busy`, to
be sent again.

**The contract with PlayGuard** (`agent_ipc.h`): after `Hello`, it sends
`AgentCmd_ConfirmsGroup` (19, one byte 1). Only then does `PopOrder` give it an
order whose intent is `SyncIntent_GroupOfflineCap` or
`SyncIntent_GroupBonusTime` (the latter also for an `add_bonus_time…` sent to a
linked console). PlayGuard shows it, and answers `OrderResult` with `applied` 1,
or 0 and `not_confirmed`. An agent from before answers
`AGENT_RC_UNKNOWN_CMD`; no schema and no protocol goes up. The agent says it can
do this in `capabilities` (`modules.playguard.group_confirm`). Their own
refusals:

| Reason | When |
|---|---|
| `no_group` | The console is linked to none (no `group.json`, a request not answered, a member that left). An order never makes, joins or leaves a group: there is no order for the members. |
| `unsupported` | `group.json` is of a newer schema: not this version's to write. |
| `no_common_limit` | Extra time for a group that shares no time today (no limit that day, or rules that are off). |
| `clock_unknown` | Extra time, and the console cannot tell the day it would be for. |
| `out_of_range` | The day's extra time is already at its most. |

Nothing an order refuses is written, so nobody's limit moves on what is not
known. The native discovery offers `group_offline_cap` (a number
over the `common` document) and the three buttons, disabled by default.

There is no order for what the group shares in a day: it is the day's limit,
and a limit order (`limit_uniform`, `limits_week`, `limit_<day>`, the weekly
limit, the breaks, the bedtime) sent to **one** linked console is the whole
group's, as below.

### The play-time settings of a group

Linked consoles keep **the same play-time settings**: every setting of
PlayGuard's time screen, changed on any of them, becomes the group's. There
is nothing to turn on: it holds as soon as a link is confirmed, and stops
when the console is unlinked (each console keeps what it then has).

| Setting | Where it lives | Told as |
|---|---|---|
| The limit of each day | `rules.json` `nominal` (the parent's week) | `days`, 7 values Sunday first, 1440: none |
| The weekly limit and the first day of the week | `rules.json` `week_budget_min`, `week_first_day` | the same keys |
| The breaks | `rules.json` `breaks` | `breaks`: `{"interval":30,"pause":5}`, `null` none |
| The bedtime | the console's parental control | `bedtime`: `{"on":true,"start":1260,"end":420}` (minutes of the day), `{"on":false}`, `null` when it differs from day to day or cannot be told |
| A bedtime that differs from day to day | the same | `bed_days`: seven entries Sunday first, `null` (none that day) or `[start,end]` |
| When the time is up | the console's parental control | `warn_only`: `true` a warning only, `false` the software is suspended |
| The "time's up" alarm | the console's parental control | `alarm_off` |

The last three keys are left out when a console cannot tell them, and an older
version skips them. `warn_only` is only told while a limit or a bedtime is set
(a console cannot be set to one or the other without).

Each console tells them in its card (`sync_time`, pure):

```json
"time":{"rev":7,"days":[60,60,60,60,60,120,120],"week_budget_min":0,"week_first_day":1,
        "breaks":{"interval":30,"pause":5},"bedtime":{"on":true,"start":1260,"end":420}}
```

- **The last change applies to all.** A change on a console (in PlayGuard, by
  an order, by the weekly reset of nothing: only what a parent sets) is told
  as a revision above every one this console has seen. A linked console that
  tells a higher revision is followed, whole. No clock is compared.
- **At the link, the console that asked gives its settings** to the one that
  accepted.
- **Two changes made at once** (the same revision, different settings): each
  console takes the stricter of each setting (the lower limit, the lower
  weekly limit, breaks rather than none and the more frequent ones, a bedtime
  rather than none, the earlier one, day by day; the software suspended, but a
  warning only when the pauses are on and one console says so, since they need
  it; the alarm sounding) as a new revision, the same on both, so they agree
  without the parent.
- What a console cannot tell or hold is skipped, never guessed.

The agent applies what it takes like a parent's order: `rules.json` is
rewritten with every other key kept (`sync_rules_set_week`,
`sync_rules_set_week_first_day`, the breaks and the weekly limit), the
console's week, bedtimes, alarm and what happens when the time is up are
written, and PlayGuard's history gets `group_limits` / `group_bedtime` /
`group_alarm` with source `group` and the id of the console
it came from. A linked console that has no `rules.json` gets one, made from
the week its console holds (`{"schema":1,"active":true,"nominal":[…]}`), and
rules that were off are turned on: the group's time is held by them. A
`rules.json` that cannot be read, or of a newer schema, is left alone (a
warning in the journal) and that console tells nothing.

While PlayGuard is on screen nothing is written under it: a change saved
there is told at once, the group's are taken when it leaves, and the lower
limit of the day applies meanwhile (below). The record,
`sd:/config/boreale/playguard/nand/<system>/sync/time_state.json`
(`{"schema":1,"time":{…}}`: the revision and the settings last told), keeps
the revision across a restart; it follows the `schema` rule and is removed
when the console is linked to none.

**Known limits.** A day's limit changed in the console's own settings, or from
Nintendo's app, is not seen as a change: while the rules are on they hold the
week in `rules.json`, linked or not, and put it back. The bedtime, the alarm
and what happens when the time is up are read from the console, so a change
made there does reach the group.

### The time the group shares

`sync_common` works out, on each console and for that console only, what the
day's limit, which is the group's, leaves it today:

```
this console's limit today = quota - what the other consoles count for
                             (never below 0, never above the quota)
```

where the quota is today's limit of the parent's week (`rules.json`
`nominal`, the same on every linked console) plus the group's extra time of
today (`extra_min` when `extra_date` is this console's day), a day at most. A
day without a limit shares nothing: each console plays as it would alone.

The agent does it with the local rules (`rules_tick`, every minute, and within
5 seconds of a linked console telling something new) and hands the result to
`sync_rules_effective` as today's ceiling: the day's limit is lowered at once,
and raised again only when the agent itself had lowered it, exactly as for
the weekly budget. One writer per console; no console writes another one's
limit. It needs PlayGuard's `rules.json` (the parent's week, `active`): without
it the common time is told and nothing is lowered. Extra time given on a
console stays on top of its ceiling, on that console. The group's extra time
is part of the ceiling; it also lifts today above the parent's week
(`SyncRulesInput.common_extra_min`), which the agent writes when the console
holds what the rules keep without it (`sync_rules_plan_common_extra`: a limit
someone else set is left alone, the console lock is not lifted). The day
goes back to the parent's week at the next reading once the extra time is of
another day, even with the rules switched off since.

While PlayGuard is on screen the rules are PlayGuard's to apply and the agent
writes no limit, but the common time is still worked out at the same pace
(the console's own count is only read): the document on the broker and
`sync/common.json` follow what the other consoles play, so PlayGuard's screen
can read the file again as it changes. `applied` and `limit_min` then say
what the console's limit is to be; the agent writes it at the turn after
PlayGuard leaves the screen.

What another console counts for:

| The linked console | Counts for | `how` |
|---|---|---|
| online, its state of today | what it played: `timer.spent_raw_min` (the console's own count), else `timer.used_min`, else `activity_today.used_min` | `live` |
| online, its state of another day (asleep since, or its midnight has not come) | nothing: yesterday's time is never counted today | `stale` |
| online, nothing read of today | nothing | `unknown` |
| offline, or never heard of, for 2 minutes or more | what it last told of today **plus the offline buffer** | `away` |

plus `reserved_min`. The buffer is the time the lost console may still play
alone; setting it aside on the others keeps the group at or below the day's limit.
It returns to the group as soon as that console is seen again. A console
cannot tell a sleeping console from one taken off the network: both cost the
others the buffer while they are away (set it to 0 to give that up: a console
alone then plays nothing more).

**A console that loses the broker** is *isolated*. For 2 minutes nothing
changes (a Wi-Fi that drops writes no limit). Then it keeps what the others
had played when it last knew, and may play the offline buffer at most beyond
what it had itself played when the link went, each day it stays alone. Its
record, `sd:/config/boreale/playguard/nand/<system>/sync/common_state.txt` (`key=value`
with a `schema`: `date`, `others`, `lost_at`), carries that across a restart:
restarting the console does not give the buffer again, nor does a link that
comes back for a few seconds. A new day alone starts from the buffer.

**Nobody is locked out by what is not known.** A day that cannot be told, a
day without a limit, the 15 seconds after the link comes up (the retained
documents are on their way) and rules that are off lower nothing. Unlinking,
on the console itself, ends the rule at once and puts the parent's limit
back; the record and the document are removed.

**Different settings on two linked consoles**: the stricter applies on each
and the document says `"conflict":true`. That is the lower day's limit for
the minute or so a console needs to take the group's (or while PlayGuard is
open on it), and, for the group's own settings changed on both at once (the
same revision), the lower buffer, the higher reserve, the lower extra time,
until the parent saves the group again (a new revision, which every console
takes).

**The document.** The agent publishes what it worked out, retained, on
`<base>/playguard/common`, and writes the same text for PlayGuard to
`sd:/config/boreale/playguard/nand/<system>/sync/common.json` (`schema` 1, when it
changes; the file is removed when there is no common time, the topic then
says `"active":false`; it leaves the broker with PlayGuard's module):

```json
{"schema":1,"group":"7f3a9c21","active":true,"status":"degraded","local_date":"2026-12-29",
 "quota_min":120,"offline_cap_min":15,"reserved_min":0,"extra_min":0,"conflict":false,
 "applied":true,"limit_min":70,"own_min":40,"others_min":50,"played_min":90,"left_min":30,
 "members":[{"id":"1a2b3c4d","online":false,"how":"away","used_min":35,"buffer_min":15,"counted_min":50}]}
```

| Key | Meaning |
|---|---|
| `status` | `off` (no linked console, or no limit today), `waiting` (not known yet: the last limit known today stays, else none), `ok`, `degraded` (a member is away or told nothing of today: the common time may be off), `isolated` (this console lost the broker; it can only say so once back, the other consoles say `degraded` meanwhile). |
| `quota_min` | What the group shares today before any extra time: **the day's limit** (the lower one on a `conflict`). The key keeps its name; it is no longer a setting of its own. |
| `offline_cap_min`, `reserved_min` | The group's settings in effect (the stricter ones on a `conflict`). |
| `extra_min` | The group's extra time today (0: none; the lower one on a `conflict`). `limit_min` and `left_min` count it; `quota_min` stays the day's limit. |
| `applied`, `limit_min` | Whether the rules hold this console to `limit_min` today (before any extra time). |
| `own_min`, `others_min`, `played_min`, `left_min` | Played here, counted elsewhere, their sum, and what this console may still play of the common time. `null` when not known. |
| `members` | The linked consoles: `online` (`null` not known), `how`, `used_min` (what it told of today, `null` nothing), `buffer_min` set aside, `counted_min`. |

Home Assistant learns that a console left the group from the others'
documents (`status` `degraded`, the member `away` with its buffer) and from
that console's `availability`.

**Known limits.** Two consoles played at the same time use the day's limit twice as
fast, and each learns the other's minutes with its state (a minute or so). A
linked console whose counter has not gone back to zero just after its
midnight is counted for a moment with yesterday's time. A console's own
extra time (`add_bonus_time`) on a linked console is the group's (see the
orders for the group). The group's extra time is for the day of
the console that gave it: a console whose clock tells another day ignores it.
While PlayGuard is on screen the agent writes no limit, so the group's extra
time reaches that console's limit when PlayGuard leaves the screen. If the
agent stops on a day lifted by the group's extra time, that weekday's limit
stays above the parent's week until the agent runs again.

### The play time of the linked consoles

`sync_group_activity` lets one PlayGuard show what the whole group played.
Nothing new is published for the recent days: a linked console reads what the
other one already keeps on the broker, and asks it for what the broker no
longer has.

**What is read.** For each linked console the agent subscribes to five
filters: its state, its availability, `activity/#` (today's `activity` and the
finished days `activity/<date>`, 14 retained), `names`, and
`playguard/<this console>/+` (what that console asks or answers this one).
What one console tells another is always below `playguard/<the other's id>/`:
an id right after `playguard/` is what the journal's filter already hides.

**Sizes, measured.** A finished day is about 170 bytes plus 48 a game and 59
an account: 4096 bytes held some 75 games a day, and `names` (about 40 bytes a
game) some 100 games. A console publishes days up to 8192 bytes, so
`BL_RX_SIZE` is now 8192: a day or a names table always arrives. An answer
from the history is cut by the sender instead: `SYNC_GA_MSG_MAX` is 3800
bytes, about 45 rows, and a larger day goes in pages.

**The history, on request.** How far back to go is PlayGuard's choice, behind
the PIN, in `nand/<system>/group_history.json` (the agent only reads it):

```json
{"schema":1,"consoles":[{"id":"1a2b3c4d","mode":"from","from":"2026-09-30"}]}
```

| `mode` | Meaning |
|---|---|
| no entry | The finished days of the broker as they come, and the days missed while this console was away. |
| `from` | Keep from that day on: ask the other console for what is missing, erase what is older. PlayGuard turns "30 days" into a date. |
| `all` | Everything the other console kept: its PlayGuard read the console's whole play log, so this goes back before PlayGuard was installed. |
| `none` | Nothing is kept; what was is erased. |

The console that wants days keeps a request, retained, on
`<base>/playguard/<other>/want`:

```json
{"schema":1,"seq":3,"from":"2026-01-01","after":"2026-03-04","until":null}
```

`from` is the first day wanted (`null`: everything), `after` the last day
already put away, `until` the last day wanted (`null`: up to the last one).
`seq` changes with each new request: the broker hands a retained request back
at every connection, and the same number is not answered twice. The other
console's agent answers from PlayGuard's dated history
(`nand/<system>/activity/<YYYY>.json`, `activity-daily`, read a line at a
time), on `<base>/playguard/<asker>/days`, not retained, **one day a
message**, two messages a turn of its loop (a few a second: a year takes a few
minutes):

```json
{"schema":1,"seq":3,"date":"2026-03-05","page":0,"n":12,"of":300,
 "rows":[{"title_id":"0100aaaabbbbcccc","name":"Star Meadow","account":"Ana","seconds":3600}],"last":true}
{"schema":1,"seq":3,"done":true,"n":300,"of":300,"first":"2026-01-02","through":"2026-12-28"}
```

`n` of `of` days is the progress. A day that does not fit is cut in pages
(`page` 0, 1…, `last` on the last one); a page that comes without the one
before drops the day, which is asked for again. Rows PlayGuard imported from a
file are not the console's own and are not sent. A console that does not
publish its play time answers `{"done":true,"refused":true}`. An answer that
stops (the link, a sleep) is asked for again after the last day put away:
when either console is back, or after two minutes without a message. A day of
the broker that comes more than a day after the last one held starts a
request for the days between (a console away for more than the 14 days the
broker keeps). The request is cleared once answered.

**What is kept**, apart from the console's own readings, in
`nand/<system>/sync/peers/<console>/`:

| File | What |
|---|---|
| `<YYYY>.json` | `activity-daily`, `schema` 1, `source` `console:<id>`, one row a line. A day answered from the history: PlayGuard's rows as they are. A day read from the broker: one row a game (no account, `"via":"broker"`) and rows without a game that an `activity-daily` reader skips, `{"total":"account","uid":…}` for each account's time and `{"total":"homebrew"}`. The history replaces a day of the broker; a day of the broker never replaces one of the history. |
| `names.json`, `today.json` | The other console's `names` and `activity` documents as they came (`today.json` every five minutes at most). Account ids and nicknames are in `names.json`. |
| `index.json` | `schema` 1, the agent's, read by PlayGuard: `covered` (ranges of dates held: a day outside them is **not known**, never "nothing played"), `days`, `bytes`, `kept_from`, `floor` (the history asked for and answered, and from when), `request` (`state` `idle`, `asking`, `receiving`, `done` or `refused`, `goal` `history` or `gap`, `got` of `of` days, `through`), `seen` (the broker's days put away). |
| `pending.jsonl`, `day.part` | What came and is not put away yet: folded into the year files after 32 days, five quiet seconds, or the end of the answer. A day cut short on the card is not put away and comes again. |

Every file follows the `schema` rule: absent is empty; a year file or an index
of a newer schema is left alone and never written over (its days are not put
away); the head and the rows of a year file are kept as written, unknown keys
included; a damaged year file is put aside as `.bad`. Unlinking, or choosing
`none`, erases the folder and takes the request off the broker; an agent
that starts sweeps the folders of consoles no longer linked.

### Who plays on the linked consoles

An account id means nothing on another console, so which accounts are the same
person is said by the parent, in PlayGuard, and the table is the same on every
console of the group (`sync_people`). PlayGuard writes
`nand/<system>/people.json` behind the parental PIN; the agent publishes it,
retained, on `<base>/playguard/people`, and follows that topic of the linked
consoles. Schema 1:

```json
{"schema":1,"group":"7f3a9c21","rev":3,"by":"1a2b3c4d",
 "people":[{"id":"5be1c0de","name":"Ana","accounts":[
   {"console":"1a2b3c4d","uid":"0123456789abcdef0123456789abcdef"},
   {"console":"9c8d7e6f","uid":"fedcba9876543210fedcba9876543210"}]}]}
```

| Key | Meaning |
|---|---|
| `group` | The group it belongs to. |
| `rev`, `by` | Its revision, and the console that wrote it. |
| `people` | At most 32, each with an `id` (1 to 16 of `[0-9a-z_-]`), the `name` the parent sees and its `accounts`: at most 64 in all, each a console id and the account's id on that console. An account is in one person at most. A person with a single account is one the parent said to keep apart; an account in no person is undecided. |

A console takes the table of a linked one when it is of its group and newer:
a higher `rev`, or the same `rev` written by the lower console id, so two
tables saved at the same time end as one. The accounts of a console this one
unlinked are taken out, and the file goes (and the topic is cleared) with the
group. The file is at most 7168 bytes, follows the `schema` rule (a newer one
is left alone and never written over) and keeps the keys this version does not
know. An account's nickname is not in it: it is in the `names` of its console
(`sync/peers/<console>/names.json`).

## Time requests

A child asks for more time from PlayGuard's child view; the parent answers
from anywhere on the broker. **Prerequisite:** the parent first turns *Time
requests* on in PlayGuard, behind the PIN (`time_requests=1` in `sync.conf`,
off by default). Without it nothing is published, the button says why, and an
answer is refused (`requests_off`).

The request asks, it grants nothing, so it needs no PIN. The console publishes
it, retained, on `<base>/playguard/time_request`:

```json
{"schema":1,"source":"agent","id":"1a2b3c4d","ts":1798000000,"expires_ts":1798001800,"minutes":30,"status":"pending","granted_min":0}
```

`status` is `pending`, `granted`, `declined` or `expired`. The console also
sends the event `time_requested` once (not retained); its `payload` is
`<id>:<minutes>`, the order that grants the time asked.

**The answer** is the order `<base>/playguard/time_request_answer/set`, plain
text or the stamped envelope: `<id>:<minutes>` (5 to 180) grants, `<id>:0`
declines. It is answered on `<base>/playguard/event` like every order, and it
is a one-shot: a retained one older than the order delay is `expired`.

- A grant is extra time, applied **without a confirmation on the console**,
  under `ask` too, once, and only for the waiting request. The other checks
  stay: `policy_off`, `timer_writes_disabled`, `read_only`, no limit today,
  console locked. On a linked console it is the group's extra time, as
  `add_bonus_time`.
- A public broker without TLS keeps its rule: the grant is confirmed on the
  console.
- `no_request`: no request waits with this id. `expired`: that one expired.
  `busy`: an answer is already being carried out.
- A grant the console refused leaves the request pending.
- An ordinary extra time order that is applied, or time given on the console,
  grants the waiting request too.

**Limits.** One request at a time. It expires unanswered after 30 minutes, at
the change of day, and when the setting is turned off. After a refusal or an
expiry, 5 minutes pass before another. It outlives the app and a restart
(`sync/time_request.txt`; a newer schema is left alone and no request is made).
The console cannot know that a phone received it: the screen says *sent*.

**Why the button cannot serve** (`SyncAskBlock`, `sync_ask_block_name`), the
first that applies: `requests_off`, `newer`, `link_off`, `policy_off`,
`timer_writes_disabled`, `read_only`, `no_limit_today`, `pending`, `cooldown`,
`clock_unknown`, `invalid`.

**Hosts.** The agent keeps the request while it runs. It hands PlayGuard a
grant like any order while PlayGuard is in front; an order whose entity is
`time_request_answer` (`sync_engine_order_approved()`) is carried out without
asking unless `AgentOrder.confirm` is set. PlayGuard talks to it after `Hello`:
`AgentCmd_AskTime` (22, `AgentAskTime`: the minutes, and whether today has a
limit), `AgentCmd_GiveTime` (23, minutes given on the console) and
`AgentCmd_GetTimeRequest` (24, `AgentTimeRequest`; `serial` moves once an
`AskTime` was carried out, `refused` says why it made nothing). An agent from
before answers `AGENT_RC_UNKNOWN_CMD`; no protocol goes up. Without an agent,
PlayGuard's own engine takes a `SyncAsk` (`sync_engine_set_ask()`), reads and
writes the file, and calls `sync_engine_ask()`, `sync_engine_time_given()` and
`SyncHost.today`.

## The update check made for all

`sd:/config/boreale/updates.conf` (`bl_updates`) keeps the newest release
of each homebrew installed (`latest.<module>=<version>`) and when the check
ran (`checked`). The homebrew that checks for its own update checks for the
others too, from the registry's `repo` of each, at most once a day
(`bl_updates_due()`); the others read the file to show an update, their own
or another's, without asking the network. A `bl_kv` file with a `schema`.

## The relay for an open homebrew

While an agent holds the console's one broker connection, a homebrew that is
open hands it its documents (service `bl:link`, protocol 1) instead of opening
a second connection, and gets back the orders that came for it. `bl_relay`
is the part both sides share: the constants, which module names may relay
(not the console's own levels: `availability`, `system`, `icon`…), which
topics a module may name below its level (no wildcard, no `..`, no leading or
trailing `/`), and the bounded queue of orders kept for one session (full:
the new order is refused and counted, none dropped). The relay moves bytes
and adds no right to the agent. The IPC service itself lives in the agent.

The client side is `bl_relay_nx` (Switch only; elsewhere it says the agent is
not there). A homebrew asks `bl_relay_open(module, version, …)`: when it returns
true the agent holds the broker connection and the homebrew publishes with
`bl_relay_publish` and reads its orders with `bl_relay_pop_order`; when it
returns false (no agent, another protocol, a module the agent refuses) the
homebrew opens its own `BlSession` as before. The wire structures and the
layout of the publish and order buffers are in `bl_relay.h`, the same text both
sides compile.

**Opening a session.** `bl_relay_open_app(module, version, name, features, …)`
says `BlRelayCmd_Open`: the range of protocols the homebrew speaks, its whole
version, the name the parent reads and what it uses (`BL_RELAY_FEATURE_*`).
The agent answers the protocol it chose, its features, its limits, and when it
refuses, why (`BlRelayReason`). Both structures start with their `size` and only
grow at their end: each side reads what it knows and leaves the rest. With an
agent from before `Open`, the client says `Hello` instead, and a refusal has no
reason (`Unsaid`). `bl_relay_open` does the same and keeps its old reply;
`Hello` stays served as it is. The agent serves the current protocol and the
previous one, the previous one for 12 months at least after the release that
brings the new.

| Reason | What to tell the player |
|---|---|
| `AppTooOld` | Update this homebrew |
| `AgentTooOld` | Update the agent |
| `NameInvalid`, `NameReserved` | Nothing they can do: the homebrew's author picks another name |
| `AlreadyOpen` | Another copy of the homebrew holds the session |
| `NoRoom` | Two homebrews already relay: close one |
| `Pending` | Allow this app in PlayGuard or Pulka, then try again |
| `Revoked` | The parent refused it: they can allow it again in the same place |
| `OtherProgram` | This name was allowed to another program (or the app is now launched another way): allow it again |
| `Off` | The app's own switch is off (`publish=0` in its registry file) |

**Names.** A module is 1 to 32 lower-case letters, digits, `_` or `-`. Not for
a relaying homebrew: the console's own levels, `playguard`, and `boreale`,
`lantern`, `sillage`, `bivouac`, `atlas`, `aurore`. Other names are free, first
allowed first served. The list of names in use, and the guide for another
author's app (client, example, what to tell the player), are in
[`relay.md`](relay.md).

### Who may relay

Another author's app relays only once the parent has allowed it. The agent
decides (`agent/source/agent_access.h`), in this order: `publish=0` in the
app's registry file refuses it (`Off`); a refusal of the parent refuses it
(`Revoked`); Pulka, installed with `publish=1`, is admitted without a question;
else the parent's grant must name the app and the program asking. Nothing
changes for PlayGuard, which talks `pg:agent`.

The two files are `bl_grants.h`'s, in `config/boreale/`, both `schema` 1:

- `relay-grants.json`, written by the app that asks the parent: under `apps`,
  one entry per module with `allowed` (without it: no decision), `publish`,
  `orders` (the two rights), `programs` (the identities it is allowed under, 4
  at most) and what the writer keeps for its screen (`name`, `granted_at`). 16
  apps at most. To revoke, set `allowed` to `false` and keep the entry. To
  allow a program, add the request's `identity` to `programs`.
- `relay-requests.json`, written by the agent alone: who waits, one entry per
  module and identity (8 at most, the one asked longest ago makes room), with
  `name`, `version`, `identity`, `program_id`, `first` and `last`. An entry goes
  once it is answered.

A grants file of a newer schema counts as absent; one that does not parse keeps
the last decisions. The agent looks every 2 seconds: a revoked app's session
ends, and the retained documents it left are emptied on the broker (their list
is `relay-topics.txt`, 16 topics an app: a seventeenth retained one is
refused). Publishing without the right answers `AGENT_RC_DENIED`; a session
without `orders` receives none. `BlRelayOpenReply.features` says which of the
two it has. `Shutdown` is refused on the session of another author's app.

**Orders kept for a closed app.** The agent stores no order: the broker's
retained message is what waits, one per topic `<module>/<name>/set`. At each
opening of a session the agent subscribes to the module's orders again, so the
retained ones come back. A retained one is handed only if its JSON object has a
root `ts` (epoch seconds) younger than `order_ttl_min` (0 counts as 1440), 300
seconds of clock skew allowed; without a `ts`, older, or ahead of the console's
clock, it is refused (with the console's clock unknown it is left where it is).
An order taken by its app, or refused for good, is emptied on the broker (an
empty retained payload) and remembered in `relay-topics.txt` as
`done=<hash>,<1: still to empty>,<module>/<name>/set` (16 topics, a hash of the
payload and never its content), so that it is not handed again after a lost
emptying or a restart. A live order needs no `ts` and is emptied once taken,
in case its sender retained it. The order topics a module was sent on are listed
with its retained documents (16 each, counted apart) and emptied when it is
revoked. An empty payload is never an order.

**Activity.** The agent alone writes `relay-activity.json` (`schema` 1,
`bl_activities_*` in `bl_grants.h`):

```json
{"schema":1,"since":1798000000,"apps":[{"module":"asktime","last":1798000100,"refused":1798000200}]}
```

`last` is when the app last spoke to the agent in a session it was allowed to
open (open, publish, order, close), `refused` when it was last refused, in
epoch seconds as in `relay-requests.json`. A member left out never happened; 0
happened with the clock unknown. A screen reads it so: no file, an agent that
records nothing; an app with a decision and no `last`, no activity since
`since`; no decision and no entry, an app never seen (one waiting is in the
requests). Refusals are recorded for apps with a decision and for Boréale's
own only, so that asking under made-up names writes nothing. 20 apps at most,
the one quiet longest making room. To spare the card the file is written when
something happens for the first time, then when its date is an hour old, or a
minute old as a session ends: a date may trail by that much while the app
runs. Nothing an app sends is in it (the journal below does show it).

**Journal.** At Info, module `relay`, one line per exchange, the app named by
its module, which a screen looks for as `app=<module> ` (with the space):

```
app=asktime opened: version 0.5.0, identity hbl, protocol 1
app=asktime refused: pending
app=asktime publish state, retained, 34 B: {"schema":1,"asking":true}
app=asktime publish state refused: queue-full
app=asktime order answer/set received, waiting for the app, 14 B: {"minutes":15}
app=asktime order answer/set taken by the app
app=asktime rights changed: publish yes, orders no, 0 not sent and 1 order(s) dropped
app=asktime backup held: asktime
app=asktime closed: 3 published, 1 order(s), 1 not sent, 0 order(s) not taken
app=asktime ended: revoked, 3 published, 1 order(s)
app=asktime emptied: asktime/state, the app was revoked
```

- A publication may add `, replaces one not sent` and `, waits: offline`; it is
  refused as `bad-topic`, `no-right`, `too-large`, `queue-full` or
  `too-many-retained`.
- An order is dropped as `app not open`, `no right to orders`, `queue full` or
  `too large or bad topic`. What the app then does with it shows in what it
  publishes: the agent is not told.
- The refusals to open are `app-too-old`, `agent-too-old`, `name-reserved`,
  `pending`, `revoked`, `other-program`, `already-open`, `no-room` and `off`; a
  name that is not one gives `an app refused: name-invalid`. `shutdown refused`
  is an app asking the agent to leave the broker.
- The content of a document or an order is written on one line, cut to fit
  (`...`), **without its texts**: the agent does not know an app's fields, so no
  string is written, whatever its member is called, at any level. A JSON
  document shows its member names (a name over 24 characters, or with anything
  but letters, digits, `_`, `-` and `.`, is `"?"`), its numbers, `true`,
  `false` and `null`; a string is `"…"`, and so is a number in a list or one of
  more than 13 characters. A content that is not JSON is written only when it is
  a number, a time of day or an order's word (`ON`, `OFF`, `PRESS`, `LOCK`,
  `UNLOCK`, `true`, `false`, `null`). Instead of it: `(empty)`;
  `(text not shown)`; `(hidden: holds the broker password)`; `(hidden: names a
  secret)` when its topic or a JSON member's name has `pass`, `pwd`, `secret`,
  `token`, `key`, `pin`, `auth`, `cred` or `cookie`; `(not text)`.
- An identical publication, opening or refusal is said once a minute, then
  `(after N repeat(s))`. A minute holds 60 lines of publications and orders and
  30 of the rest, then `N line(s) about apps left out: too many at once`. The
  journal's size stays bounded by `log_max_kb` and `log_keep_files`.

**What an identity is worth.** The kernel writes the process id beside `Open`;
the agent asks `pm:info` what it is: `hbl` for any `.nro` (they all run as the
homebrew loader, so none can be told from another), else the title's or
sysmodule's program id. `Hello` sends no process id, nor can a Switch 2 be
asked yet: `unknown`. So the identity catches mistakes and name clashes, and is
no proof. A homebrew that wants to can still: take the name of an app allowed
under `hbl` or `unknown`; say it is Pulka while Pulka is installed, publishing
under `pulka/` and receiving its orders when Pulka is closed; write the grants
or a registry file itself, since every homebrew writes the whole SD card; talk
`pg:agent` as PlayGuard does; read `link.conf` and reach the broker without the
agent; or ask for `Shutdown` on a session that names no module. The agreement
tells a parent which apps use the link. It does not stop a hostile one.

**Rate.** The agent sends at most 10 publications a second for one module.
The rest waits, the newest of a topic replacing the one before; four topics
wait at most, a fifth is refused.

On a Switch 2 there is no service to register: the agent is a kaiHEN plugin
(`boreale-link`). `bl_relay_nx` sees kaiHEN by the `ldr:ro` session its loader
hands homebrews, opens the plugin through HEN and says `BlRelayCmd_Attach`
before the usual commands; a homebrew changes nothing. A plugin from before the
relay refuses it, and the homebrew keeps its own connection.

The oldest kaiHEN supported is 1.0.0. `console_kaihen_support_read()`
(`modules/playguard/core/console_info.h`) says whether the running one is, for
a homebrew to ask for the update; see
[the agent's README](../agent/README.md#the-oldest-kaihen-supported).

## The waiting backups

An app of the console writes a backup, already encrypted, on the SD card before
it sends it (boreale-kit's `core/outbox.h`,
`sd:/config/boreale/outbox/<homebrew>/`). When the app is closed before the
end, the agent sends it (`agent/source/agent_outbox.c`), with the access the
app sealed in `lantern.json`. It never has the key the backup is encrypted
with.

**Holding a box.** Before it writes or reads its box, an app calls
`bl_relay_outbox_hold(homebrew, &busy)` and waits while `busy`
(`BlRelayCmd_OutboxHold`): the agent leaves a held box alone and stops a
sending under way. The hold ends with `bl_relay_outbox_release` or with the
process. The protocol stays 1: an agent from before these commands, or one
that sends no backups (a Switch 2 for now), answers an unknown command, and
the app goes on as without one.

**When it sends.** Only with no game in front, the network up and the agent not
asked to leave; the remote link may be off. A game started, a hold or a
Shutdown stops an upload, and that try does not count. A failure that may pass
is tried again after 1, 5 and 30 minutes, then each hour, until `expires`
(seven days at most).

**Plain HTTP.** An `http://` address of the box is used only when `send.json`
lists it in `clear_ok` (`["192.168.1.20:8080"]`), which the app writes once the
person accepted it for that server; `schema` stays 1. It also needs a device key
(a bare token never goes in clear), and the address reached must be a local one.
Otherwise nothing is sent: with no usable address the box is `failed`,
`refused`.

**What it asks first.** The handshake without the token, to check the server's
`uid` (a LAN address is another device's on another network), then with it.

| What the server says | `send.json` |
|---|---|
| `200` or `201` | `state` `sent` |
| `403` `agreement_required` | `failed`, `terms` |
| `401`, or an anonymous account | `failed`, `signed_out` |
| Backups closed, the right withdrawn, `404`, another `403` | `failed`, `closed` |
| A frozen account, `400`, `422` | `failed`, `refused` |
| Above `app_backup_size`; `413` under it | `failed`, `too_large`; `full` |
| Another `uid` at the box's only address | `failed`, `other_server` |
| No answer, `408`, `429`, `5xx` | still `pending`, `tries` and `tried` written |

**A pinned key.** When the server's entry in `lantern.json` holds `spki` (64
hex digits), the agent talks to that key only (`lantern_pin`), whatever the
certificate: the person pinned it in an app, and the agent, which has no screen,
never trusts another. Plain `http://` addresses of the box are then not used. An
address with another key is sent nothing; when every address of the box shows
one, or only plain ones are left, it is `failed`, `pinned`. With a second
address that did not answer, it stays `pending`: another device may be answering
on this network. An `spki` that cannot be read leaves the box as it is.
Without `spki` the console's `ssl` service checks the certificate against its
authorities, and a server that fails is sent nothing. On a Switch 2 no pinned
key is checked yet.

A signature
refused as expired is made again with the server's clock (SPEC.md `L-5.4-8`).
When `lantern.json` no longer holds the server, both files of the box are
erased. Once `sent` or `failed`, `send.bin` is erased and `send.json` stays for
the app to read. A newer `send.json` or `lantern.json` is left as it is.

## Tests

```sh
make test          # the host tests, with the address and undefined-behaviour sanitizers
```

`tests/address` covers local and public addresses; `tests/codec` covers the JSON writer, the MQTT codec, the topic filters and
the `key=value` reader with its schema and round trip; `tests/link_conf` the
shared broker settings; `tests/app` the registry's files; `tests/cache` the
shared cache of icons and names; `tests/prefs` the shared look;
`tests/updates` the update check's file; `tests/latest` the agent's readings (file, version of a tag, a redirect and switchbrew's table, read in pieces); `tests/agent_conf` its settings; `tests/cards` the cards on a Switch 2 (when one is due, its words, a newer file); `tests/pulse` the life marks (when one is due, a wake, the line); `tests/log` the journal's lines, levels, buffer and rotation; `tests/rules` the play timer's local rules (`rules.json`, the week to write, the agent's record); `tests/breaks` the eye-care pauses; `tests/owners` the homebrews given to an account (the file, and their time never counted twice); `tests/apply` the orders for them and for the weekly budget (`break_interval`, `break_pause`, `week_budget`); `tests/http` the GET over a scripted stream (a head of several KB, a redirect, the body in pieces, failures); `tests/ntp` the SNTP packet's checks; `tests/notices` the JSON reader and
the shared bell's files; `tests/relay` the relay's module and topic rules and its
queue of orders; `tests/ask` the child's time request; `tests/agent` the agent's two services, who may relay and the grants and requests files; `tests/agent` the agent's two services, who may relay and the grants and requests files; `tests/orders` the order's versioned envelope and its shelf life and the clock check (`sync_order_unwrap`, `sync_order_expired`, `sync_order_clock_doubt`, `order_ttl_min`); `tests/session` runs the session against a fake
broker kept in memory, with a scripted clock (`tests/session/fake_broker.h`, which `tests/engine` shares to run the sync engine's orders: expiry, live orders, clocks, and the group's topics); `tests/group` the linked consoles (the document's schema rule, the file written again, the link on both consoles, what unlinks and what does not, the offline buffer and the reserved part); `tests/common` the time they share (what each console counts for, a console away and its buffer, a console alone, the record's schema rule, settings that differ, the document); `tests/group_activity` the play time they give each other (the files' schema rule, a day of the broker put away, the history asked for and answered a day a message, pages, an answer cut and asked again, the days missed, what is erased); `tests/people` who plays (the schema rule, unknown keys kept, the changes, which of two tables wins); `agent/host/smoke-group.sh` links two host agents on a real Mosquitto, shares a quota between them (a console lost, the broker gone, unlinking), passes who plays from one to the other and has one take the other's history. CI runs them under gcc and
clang, and builds every source for the Switch in devkitPro's image.


License: see the [README](../README.md#-license-and-credits).
