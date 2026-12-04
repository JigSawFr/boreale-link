<div align="center">

<img src=".github/readme/banner.png" alt="boreale-link" width="100%">

</div>

The remote link the Boréale homebrews share: an MQTT 5.0 / 3.1.1 client, the
session with the broker, TLS through the Switch's own `ssl` service, a JSON
writer and the reader of the small `key=value` files. Written in C, with no
allocation and no thread of its own, so the same code runs in an app and in
a sysmodule with a static heap.

It knows nothing of any homebrew in particular: what goes over the link (the
documents, the orders, the Home Assistant discovery) belongs to the homebrew
that uses it. [PlayGuard](https://github.com/JigSawFr/PlayGuard) is the first
of them; this code comes from its `source/link/`.

## What is in it

| File | What it does |
|---|---|
| `source/mqtt_packet.{h,c}` | MQTT 5.0 and 3.1.1 packets, encoded into and decoded from caller buffers, and topic filters. No I/O. |
| `source/mqtt_client.{h,c}` | A small client over any byte stream (`BlIo`): CONNECT with a last will, PUBLISH (QoS 0, whole or in pieces), SUBSCRIBE, keep-alive. |
| `source/bl_session.{h,c}` | One session with the broker: the last will `offline` and `online` on `<base>/availability`, the fallback from 5.0 to 3.1.1, the pause between attempts (5 s doubling up to 5 min), a console that slept past the keep-alive, publishing under `<base>`. |
| `source/bl_net.{h,c}` | The plain TCP stream (POSIX sockets: libnx on the Switch, the host's elsewhere) and a monotonic clock. |
| `source/bl_tls.{h,c}` | The stream over TLS through the console's `ssl` service, with an optional private certificate authority. Switch only. |
| `source/bl_json.{h,c}` | A JSON writer into a fixed buffer. |
| `source/bl_kv.{h,c}` | The flat files' reader: `key=value`, one per line, `#` comments; their `schema` and the round trip of the keys a version does not know. |
| `source/bl_link_conf.{h,c}` | `sd:/config/boreale/link.conf`, the broker's settings every homebrew of the console shares: host, port, TLS, MQTT version, credentials, the console's id and name, the topic and discovery prefixes. |
| `source/bl_jread.{h,c}` | A JSON reader without allocation: the text cut into tokens kept in the caller's array, strings unescaped, the members a version does not know copied as written. |
| `source/bl_notices.{h,c}` | `sd:/config/boreale/notices/<module>.json`, the shared bell: each homebrew's notices (to do, going on, failed, for information), already written in the console's language, each with a route that opens its homebrew at a screen (`--open=<route>`). |
| `source/bl_updates.{h,c}` | `sd:/config/boreale/updates.conf`, the newest release of each homebrew as the last update check found it: one homebrew checks for all, at most once a day. |
| `source/bl_latest.{h,c}` | `sd:/config/boreale/latest.conf`, what the console runs on as the agent last saw it: the newest Atmosphère, hekate, sys-patch, Nintendo firmware and Home Assistant integration, and how far the network and user clocks are from a time server. Also reads a version out of a release tag, a redirect and switchbrew's table. |
| `source/bl_agent_conf.{h,c}` | `sd:/config/boreale/agent.conf`, the agent's own settings: `check_versions`, `check_clock` (both on by default), `ntp_server`, and the journal's `log_level`, `log_max_kb`, `log_keep_files` (`schema` 2), with setters for a settings screen. |
| `source/bl_trace.{h,c}` | How the transport (net, TLS, MQTT, session, HTTP, NTP) and the console readers write to the caller's journal: `BL_TRACE(level, module, fmt, …)` hands one line to the sink the caller installed (`bl_trace_set`, `bl_trace_level_set`); no sink or a level over the threshold is one integer comparison, before any argument is evaluated. Host-tested (`tests/log`). |
| `source/bl_log.{h,c}` | The journal's line format (`HH:MM:SS.mmm L module text`) and its reader (older lines still read), the levels and the zero-cost test before formatting, the write buffer, and the size-rotated file (`agent.log`, `.1` … `.N`). Host-tested (`tests/log`). |
| `source/bl_http.{h,c}` | One HTTP/1.0 GET over a `BlIo` (plain or TLS): status, `Location`, the body in pieces. |
| `source/bl_awake.{h,c}` | The time the console slept through, seen as late rounds of a ticker thread (the agent's watchdog): a read's duration leaves it out, so a service call blocked around a sleep is not counted as a hang. A call blocked by a sleep the ticker did not see (threads kept running) is said too (`bl_awake_unseen`). Host-tested (`tests/awake`). |
| `source/bl_ntp.{h,c}` | One SNTP sample over UDP, read-only (the packet's checks are plain C). |
| `source/bl_prefs.{h,c}` | `sd:/config/boreale/prefs.conf`, the look the homebrews share (language, theme, text size, effects, density): each follows it by default and may keep its own. |
| `source/bl_cache.{h,c}` | `sd:/config/boreale/cache/`, the games' icons and names read from the console, shared by the homebrews: one rule for emptying it (the console language changed, the icons over their bounds). |
| `source/bl_app.{h,c}` | `sd:/config/boreale/apps/<module>.conf`, the registry of the Boréale homebrews installed: each writes its own file when it starts (name, version, `.nro`, icon, releases, `publish`). The file is also what unlocks the homebrew's module in the agent (`bl_app_unlocks()`). |
| `agent/` | The shared agent sysmodule: the remote link's background process (`bl:link` relay, `pg:agent`), built with boreale-kit's `source/core` next to this library (from an app, or by this repository's CI and releases at `agent/KIT_REF`); a release carries `boreale-link.zip` and its manifest. See `agent/README.md`. |
| `modules/playguard/sync/sync_rules.{h,c}` | The play timer's local rules, applied by the agent without the remote link: `nand/<system>/rules.json` (the week the parent set, and its `breaks`), the effective week never above it, what to write and what the agent last wrote (`rules_state.txt`). Pure, host-tested (`tests/rules`); the agent reads and writes the console around it. |
| `modules/playguard/sync/sync_breaks.{h,c}` | The eye-care pauses: after I minutes of play in a row the day's limit is armed as an alarm at the end of the block; a pause (the play time standing still for P minutes) or playing on starts the next one. The same rule as PlayGuard's `break_logic`. Pure, host-tested (`tests/breaks`). |
| `modules/playguard/sync/sync_seen.{h,c}` | When PlayGuard last opened and closed, as the agent saw its sessions (`app_seen.txt`, `schema` 1). Pure, host-tested (`tests/seen`). |
| `modules/playguard/sync/sync_week.{h,c}` | The weekly play budget's rule: local dates, the day ledger (`week_ledger.txt`, `schema` 1) and the week to hold from the budget, what was played and the days to come. Pure, host-tested (`tests/week`); used by `sync_rules`. |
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
the console's id (8 lower-case hex digits, made once) and name, and the
topic and discovery prefixes (`boreale`, `homeassistant`). It is set once,
from the screen of the homebrew that offers one (PlayGuard's *Remote
access*), and read by the others and their sysmodules; each homebrew keeps
its own keys (what it publishes, how it takes orders) in its own file.
Being a `bl_kv` file with a `schema`, a homebrew of another version keeps
the keys it does not know when it writes it, and never writes over a file
of a newer schema.

## The registry of the homebrews installed

Each Boréale homebrew writes `sd:/config/boreale/apps/<module>.conf`
(`bl_app`) when it starts, `<module>` being its topics' level
(`playguard`, `playshelf`): its name, its version, where its `.nro` is and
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
streams an icon from `bl_cache_icon_path()`.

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
for more than its broker. Both checks are on by default (no file, or a key missing): the version check reads the release pages twice a day, the clock check makes one SNTP request a day; a key set to `0` turns one off. An `agent.conf` that already says `check_versions=0` keeps it off, nothing rewrites it: set it to `1` (a homebrew's settings screen does it through `bl_agent_conf_set_*`). It only reads: the agent never sets a clock, which would reset the play time.

```
schema=2
check_versions=1         the newest Atmosphère, hekate, sys-patch, firmware and boreale-ha, every 12 h (default)
check_clock=1            the console's clocks against a time server, every 24 h (default)
ntp_server=pool.ntp.org   the server for the clock check
log_level=info           the agent's journal: error, warn, info (default), debug or verbose
log_max_kb=512           agent.log's size before it rotates (256-2048)
log_keep_files=3         rotated files kept, agent.log.1 … .N (1-10)
```

### The agent's journal

`sd:/config/boreale/agent.log` holds the agent's journal, one record per line
(`bl_log`): `10:42:07.315 I link started (host, tls)`, the time of day to the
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

The agent's checks thread reads the release pages (`github.com/<repo>/releases/latest`
redirects to the newest tag: no API, no rate limit) and switchbrew's
`System_Versions` table over TLS, and one SNTP sample over UDP. A failure keeps
what was known and tries again after 10 minutes, doubling up to 2 hours. The
result is `sd:/config/boreale/latest.conf` (`bl_latest`, a `bl_kv` file with a
`schema`), read by the homebrews, and the `latest` and `clock` objects of the
`system` document for Home Assistant. `clock_network` and `clock_user` are the
seconds the console's clock is ahead of the server's (negative: behind), to the
second, which is all SNTP's whole seconds give. A clock that cannot be read is
published null (`network_drift_s`, `user_drift_s`) with its Result in
`network_error` / `user_error` (`clock_network_rc`, `clock_user_rc` in
`latest.conf`), and the other clock is published all the same. The checks need the network the
link starts: they wait while the link is off.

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

## Tests

```sh
make test          # the host tests, with the address and undefined-behaviour sanitizers
```

`tests/codec` covers the JSON writer, the MQTT codec, the topic filters and
the `key=value` reader with its schema and round trip; `tests/link_conf` the
shared broker settings; `tests/app` the registry's files; `tests/cache` the
shared cache of icons and names; `tests/prefs` the shared look;
`tests/updates` the update check's file; `tests/latest` the agent's readings (file, version of a tag, a redirect and switchbrew's table, read in pieces); `tests/agent_conf` its settings; `tests/log` the journal's lines, levels, buffer and rotation; `tests/rules` the play timer's local rules (`rules.json`, the week to write, the agent's record); `tests/breaks` the eye-care pauses; `tests/apply` the orders for them and for the weekly budget (`break_interval`, `break_pause`, `week_budget`); `tests/http` the GET over a scripted stream (a head of several KB, a redirect, the body in pieces, failures); `tests/ntp` the SNTP packet's checks; `tests/notices` the JSON reader and
the shared bell's files; `tests/relay` the relay's module and topic rules and its
queue of orders; `tests/orders` the order's versioned envelope and its shelf life (`sync_order_unwrap`, `sync_order_expired`, `order_ttl_min`); `tests/session` runs the session against a fake
broker kept in memory, with a scripted clock (`tests/session/fake_broker.h`, which `tests/engine` shares to run the sync engine's orders: expiry, live orders, clocks). CI runs them under gcc and
clang, and builds every source for the Switch in devkitPro's image.

## License

GPLv3 or later (see [LICENSE](LICENSE)).
