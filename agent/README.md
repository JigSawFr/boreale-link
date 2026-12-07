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
broker (`bl:link`'s Shutdown), stops it, keeps the previous `exefs.nsp` as
`exefs.nsp.bak`, starts the new one and waits up to 10 s for its `Hello`; when
it does not answer, the new one is stopped and the previous one put back and
started again (PlayGuard's `source/action/agent_update.cpp` on the kit's `sysmodule_flow`, host-tested in
boreale-kit's `tests/sysmodule_flow/`).

## What it does

- Connects to the broker set in `sd:/config/boreale/link.conf` (the same
  settings as PlayGuard, same session engine: `modules/playguard/sync/sync_engine.c` on
  boreale-link's `bl_session.c`),
  as the client `bl-<id>-link`, with `offline` as its last will. `<id>` is
  this system's: on an emuMMC it differs from the sysMMC's, so the two are
  two devices ([`docs/sync-protocol.md`](https://github.com/boreale-labs/PlayGuard/blob/main/docs/sync-protocol.md)).
- Every `poll_s` seconds, reads the parental controls and the play timer
  through PlayGuard's own service layer (`modules/playguard/core/`), and the play log of
  the last 7 days (`pdm:qry`, no game names: those come from `names.txt`,
  which PlayGuard writes), and publishes `state`, `activity` and, after
  midnight, the finished day.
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
  journals it at Info level. A live order, a stamp in the console's future or
  an unknown console clock are never expired, and the settings (limits,
  bedtime, switches) stay retained without a delay. An envelope with a newer
  `schema` is refused as `invalid`, never guessed at.
- Puts the usual limit back by itself the day after extra time, as PlayGuard
  does (not while the lower limit would stop the game in progress, on the
  same weekday a week later). The day after "no more play today", or when
  the usual limit was "no limit", it leaves the question to PlayGuard.
- Checks, when `agent.conf` asks (both checks are on by default), the newest Atmosphère, hekate,
  sys-patch, firmware and Home Assistant integration, and the console's clocks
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
reads the console again by itself. *Console › Remote access* then says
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

## Files

In `sd:/config/playguard/`, as PlayGuard's: it reads `sync.conf` and
`sync/profiles.txt`, shared by every system on the SD card; in this system's
folder, `nand/<system>/sync/` (`sysmmc`, `emummc` or `unknown`, as PlayGuard
names it), it reads `nro_state.txt`, `names.txt` and `icons.txt` and writes
`agent_icons.txt` (the icons it published itself),
`agent_state.txt` (what it changed: extra time, console lock, a relock
pending), `app_seen.txt` (when PlayGuard last opened and closed, published as `console.app_launched` and
`console.app_closed` in the state document; `schema` 1), `agent_events.log` (the orders it carried out, imported into
PlayGuard's history) and `agent_watchdog.log` (where its loop stopped, when
it stopped; PlayGuard's report shows the last lines; the time the console slept is not counted in a read's duration); a report asked for from
Home Assistant goes to
`logs/reports/` with PlayGuard's. In `sd:/config/boreale/` it reads `agent.conf` (its checks, the journal's level and rotation) and writes `latest.conf` and `agent.log`, its journal (the library's README, « The agent's journal »). At boot it waits up to 10 s for the SD card,
then tries again every 30 s.
Details: [`docs/sync-protocol.md`](https://github.com/boreale-labs/PlayGuard/blob/main/docs/sync-protocol.md).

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
- **From this repository**, as the CI and a release do: check boreale-kit out at the
  commit `KIT_REF` names, next to this repository, then `make` here and
  `AGENT_VERSION=1.2.0 ./dist.sh`.

- **On a desktop** (`agent/host/`): the same `main.c` against a made-up console,
  to test what the agent publishes with a real broker. See
  [`host/README.md`](host/README.md).

## Release

A release of this library (a `vX.Y.Z` tag) carries the agent
(`.github/workflows/agent-release.yml`, built as `ci.yml`'s `agent` job builds it):

| Asset | What it is |
|---|---|
| `boreale-link.zip` | The SD card's layout (`atmosphere/contents/4200000000504741/`: `exefs.nsp`, `flags/boot2.flag`, `toolbox.json`, `LICENSE.txt`), to unzip at its root; reproducible |
| `boreale-link.nsp` | The exefs alone |
| `boreale-link.json` | The manifest the homebrews read (`schema` 1): `version`, the `bl:link` `protocol` it speaks, `tid`, the nsp's `sha256`, the `kit` commit it was built with |
| `SHA256SUMS.txt` | The sums of the three above |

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
when a call on it hangs); TLS through the console's `ssl` service.

PlayGuard's `make test` also runs `tests/agent_e2e/`: the session engine and the relay
service, assembled as `main.c` does without libnx, against a real MQTT broker
(mosquitto, its command-line clients watching and driving it). It covers the
console's documents on connection, a relayed homebrew, PlayGuard's orders, and
the module going off and on. Without mosquitto it skips itself; CI installs it
and sets `REQUIRE_MOSQUITTO`, which makes that a failure.

## Not tested on a console yet

Everything here builds and its logic is host-tested, but the IPC server, the
start without a reboot from PlayGuard (`pm:shell`), TLS and the share of the
`pctl:a` service with the HOME menu's PIN prompt still have to be tried on
hardware.

## License

GPLv3 (see [`../../LICENSE`](../LICENSE)).
