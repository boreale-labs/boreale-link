# The relay, for other authors

While the Boréale agent runs on a console, it holds one connection to the
user's MQTT broker. Your homebrew can hand it documents to publish there and
receive orders back, through the service `bl:link`, instead of asking the user
for a broker password and opening a connection of its own.

**Licence.** The client is GPLv3 or later, like all of boreale-link. An app
that includes it must be distributed under a GPL-compatible licence, with its
source.

## Before you start

**What is not out yet.** The agent released with PlayGuard 1.4.0 (boreale-link
0.3.0) does not offer `bl:link`: with it, your app finds no relay. The screen
where a parent allows an app is coming in PlayGuard and Pulka and is not in a
release either. There is no date. Today the relay is on `main` only, tested on
a desktop and never yet on a console. Protocol 1 may still change until an agent
release ships it; from that release on, [the rules below](#versions) apply.

**What the parent's agreement does not prove.** It says which apps use the
link. It does not stop a hostile one. On a Switch 1, every `.nro` started from
hbmenu runs under the same identity, the homebrew loader's, so the agent cannot
tell one `.nro` from another: an app that takes the name of an allowed `.nro`
is let in. A homebrew also writes the whole SD card, the agreements included,
and can read the broker's settings and connect by itself. On a Switch 2 the
agent reads no identity at all. Do not tell your users more than that.

**What your app must not do.** Do not read `sd:/config/boreale/link.conf`, and
do not connect to the broker yourself when the agent refuses or is absent:
going around the refusal is going around the parent. Show why, and stop using
the link. That file is shared settings of Boréale's own apps, which are moving
to a sealed password: a file you read may not hold it.

## Add the client

```sh
client/export.sh path/to/your-app/client   # from a clone of boreale-link
```

copies the sources (`bl_relay`, `bl_relay_nx` and the two small modules they
need) and the licence into a folder of yours. Compile its `.c` files with
libnx and add it to the include path. [`examples/relay`](../examples/relay/) is
a complete app built this way (`make -C examples/relay`): it waits for the
parent's agreement, publishes a document and shows the orders it receives.

The client is not thread-safe: one thread drives it.

## Open a session

```c
#include "bl_relay_nx.h"

BlRelayOpenReply reply;
if (bl_relay_open_app("relaydemo", "1.0.0", "Relay demo",
                      BL_RELAY_FEATURE_PUBLISH | BL_RELAY_FEATURE_ORDERS | BL_RELAY_FEATURE_RETAINED,
                      &reply, NULL)) {
    /* connected */
} else if (!bl_relay_available()) {
    /* no agent, or one without bl:link */
} else {
    printf("%s\n", bl_relay_reason_text(reply.reason));
}
```

The arguments are your [module name](#module-names), your version, the name the
parent reads and what you use. The reply gives the protocol chosen, the
features the agent grants, its limits, the console's id and whether the broker
is reached. Check `reply.features`: a parent may allow publishing only, or
orders only.

### When it is refused

| `reply.reason` | What `bl_relay_reason_text` says | Ask again? |
|---|---|---|
| `Unsaid` | Refused without a reason: update the agent. | No |
| `AppTooOld` | Update this app. | No |
| `AgentTooOld` | Update the agent. | No |
| `NameInvalid`, `NameReserved` | This app's name is not valid / is reserved: tell its author. | No |
| `Pending` | Waiting for a parent: allow this app in PlayGuard or Pulka. | Yes |
| `Revoked` | A parent refused this app. PlayGuard or Pulka can allow it again. | Yes |
| `OtherProgram` | This name was allowed to another program: allow it again. | Yes |
| `AlreadyOpen` | Another copy of this app is already connected. | Yes |
| `NoRoom` | Two apps already use the link: close one. | Yes |
| `Off` | The link is switched off for this app. | Yes |

A value you do not know is a refusal like another. The values never change
meaning; new ones are added at the end.

### Waiting for the parent

The first time, the answer is `Pending` and the agent writes down that your app
asked. A parent allows it in PlayGuard or Pulka, behind PlayGuard's code when
PlayGuard is installed. Keep the screen up, say what you are waiting for and
ask again every few seconds, as the example does: the agent writes the SD card
for a repeated request at most once an hour. The session opens without
restarting your app.

The parent can take the agreement back at any time. Your session then ends:
calls answer `BL_RELAY_RC_NO_SESSION` while `bl_relay_connected()` still says
true. Call `bl_relay_close()` and open again to learn why. The agent also
empties the retained documents your app left on the broker.

The agreement holds for the program that asked. Launching your app another way
(a forwarder instead of hbmenu, or the reverse) gives `OtherProgram`, and the
parent allows it again.

The agent keeps the date your app last spoke to it, and the date it was last
refused, for the parent's screen (`relay-activity.json`, see
[reference.md](reference.md#who-may-relay)). Its journal, on the SD card, shows
every exchange: openings, refusals, and each document you publish and order you
get **with the shape of its content, never its texts**: member names, numbers,
`true`, `false` and `null`, every string as `"…"` (the exact rule:
[reference.md](reference.md#who-may-relay)). A content whose topic or JSON member
is named like a password, a token or a key is left out whole. A secret written as
a number, outside a list, under another name would still show: send secrets as
strings.

## Publish

```c
static const char doc[] = "{\"schema\":1,\"minutes\":15}";
uint32_t rc = bl_relay_publish("request", doc, sizeof(doc) - 1, true /* retained */);
```

It is published at `<prefix>/<console id>/<module>/request`. The prefix is the
user's setting (`boreale` by default); the id is `reply.console_id`. You can
only name topics below your own module: levels of letters, digits, `_`, `-` and
`.`, separated by `/`.

**Put an integer `schema` at the root of every document**, because someone
else's program reads it. Adding a field keeps the number; a field that changes
meaning raises it. A reader skips what it does not know and treats a newer
`schema` as absent.

`0` means the agent has taken the document, not that the broker has it. It
sends it at its own pace, and keeps **one waiting document per topic**: a newer
one replaces it. So publish states, not a stream of events that must all arrive.

| Result | Meaning |
|---|---|
| `BL_RELAY_RC_DENIED` | The parent did not give the right to publish |
| `BL_RELAY_RC_FULL` | 4 topics already wait, or a 17th retained topic: try later, or use fewer |
| `BL_RELAY_RC_TOO_LARGE` | Over 4096 bytes |
| `BL_RELAY_RC_NO_SESSION` | The session ended: see above |

The agent creates no Home Assistant entity for your documents. An MQTT sensor
or an automation reads them like any topic.

## Receive orders

An order is a message on `<prefix>/<console id>/<module>/<name>/set`, one level
for `<name>`. Poll for them, a few times a second is enough:

```c
BlRelayInOrder order;
bool got = false;
if (bl_relay_pop_order(&order, &got) == 0 && got) {
    /* order.sub is "<name>/set"; order.payload, order.payload_len */
}
```

An order is at most 256 bytes and has no terminating NUL. Check it as you would
any input from the network. Eight orders wait at most; past
that the new ones are refused and counted (`bl_relay_status`).

### An order sent while your app is closed

A plain order reaches an open session only: sent while your app is closed, it is
lost. To have it wait, whoever sends it does two things:

- publishes it **retained**, so that the broker keeps the last one of that topic;
- makes it a JSON object with a **`ts`** at its root, the moment it was sent, in
  seconds since 1970 (UTC): `{"schema":1,"ts":1798000000,"minutes":15}`.

When your session opens, the agent hands you what waited, with `order.retained`
true. Read your `ts` to say how old it is ("answered 10 minutes ago"). The agent
stores no copy of it, and protects you from an old one:

| A retained order | What happens |
|---|---|
| Sent within the console's order delay | Handed to your app |
| Older than the delay | Not handed |
| Without a `ts`, or stamped ahead of the console's clock | Not handed |
| Already taken by your app | Not handed again, restarts included |

The delay is the one the parent set for PlayGuard's own one-shot orders: 30
minutes by default, 24 hours at most, and 24 hours when it is turned off. The
clocks may differ by 5 minutes. While the console's clock is not set, nothing
that waited is handed.

**An order is handed once.** As soon as your app takes one, or the agent refuses
a waiting one for good, the agent publishes an empty retained payload on its
topic, which removes it from the broker (your sender sees that empty message).
Keep whatever you need from it. An empty payload is never an order. A topic keeps
one order, the last: use one topic per subject (`answer/set`, `message/set`).

### Orders to confirm on the console

When the console reaches a public broker without TLS, anyone on the way can
write an order. Such an order is handed to your app only if it opened its
session with `BL_RELAY_FEATURE_CONFIRMS`, and `order.confirm` is then true:
show it to the person and carry it out only if they accept. Without the
feature, your app publishes as usual but receives no order from such a broker.

## Limits

| | |
|---|---|
| Apps connected at once | 2 |
| One document | 4096 bytes |
| One order | 256 bytes |
| Topic below your module | 95 characters |
| Documents waiting | 4 topics |
| Publications sent | 10 a second for your module |
| Retained topics | 16 |
| Orders waiting | 8 |
| A retained order waits | The console's order delay (30 minutes by default, 24 hours at most) |

`BlRelayOpenReply` carries the sizes, the queues and the rate of the agent you
talk to: prefer them to these numbers.

## Versions

`bl_relay_open_app` says the oldest and newest protocol your client speaks
(command `Open`); the agent picks the highest both know. The structures start
with their size and only grow at their end, so a newer side and an older one
understand each other. The agent serves the current protocol and the previous
one, the previous one for **at least 12 months** after the release that brings
the new one. Update your copy of the client within that time.

### From `Hello` to `Open`

The first relay had one command, `Hello`: one protocol number, and a refusal
without a reason. It is still served. `Open` sits beside it, and the current
client says `Open`, then falls back to `Hello` with an agent that does not know
it, so `bl_relay_open` and your code keep working when you take the new
sources.

One thing changes for your users. `Hello` sends no process id, so an app
allowed through it is allowed under an unknown identity; with `Open` the agent
reads who asks. The first launch after the update answers `OtherProgram`, and
the parent allows the app once more.

## Module names

A module is your level under the console's topics: 1 to 32 lower-case letters,
digits, `_` or `-`. Names are free: the first one a parent allows keeps it on
that console. To avoid two apps meaning different things by one name, add yours
here by a pull request.

| Name | Used by |
|---|---|
| `playguard` | PlayGuard (reserved) |
| `pulka` | Pulka |
| `asktime` | [Ask for Time](https://github.com/sobraghe/ask-for-time) |
| `relaydemo` | The example of this repository |

Reserved, and refused by the agent: `availability`, `capabilities`, `system`,
`icon`, `integration`, `notices` (the console's own levels), `boreale`, `lantern`, `sillage`, `bivouac`, `atlas`, `aurore`.

## Where the rest is

[`reference.md`](reference.md#the-relay-for-an-open-homebrew) has the agent's
side: the files of the agreements, what the identity is worth, the commands and
their structures.
