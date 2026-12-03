# The agent on a desktop

`agent/source/main.c`, **unchanged**, built for Linux. What the agent asks of
the console (parental controls, play log, clocks, `set:sys`, the console's own
readings) is answered by a small model in memory (`fake_console.c`); the two
IPC services (`pg:agent`, `bl:link`) are replaced by a control channel on
stdin (`host_ipc.c`) that makes the same calls the IPC thread makes. Everything
between them is the console build's code: the session engine, the documents
(`state`, `activity`, `system`, `notices`, `capabilities`, discovery), the
relay, the rules, the journal, and the broker connection over TCP (no TLS).

It exists to test what the agent really publishes and how it reacts without a
console: boreale-ha runs it against Mosquitto, and `smoke.sh` here does the
same in this repository's CI (`host-agent` job).

## Build and run

Like the console build, it needs boreale-kit beside this repository (headers
and pure code; `agent/KIT_REF` names the commit).

```sh
make -C agent/host                      # -> agent/host/out/boreale-link-host
agent/host/smoke.sh                     # needs mosquitto and mosquitto-clients
agent/host/out/boreale-link-host <dir> [<commands>]
```

`<dir>` is the working directory; the console's SD card is the folder
`<dir>/sdmc:` (the agent's paths are `sdmc:/config/boreale/…`, relative here).
Put there what a console has: `config/boreale/link.conf` (the broker, with a
`console_id`), `agent.conf`, `apps/playguard.conf` and the `.nro` it names (the
module is off without them), `config/playguard/nand/<system>/…` for PlayGuard's
files. The agent runs as it does on a console: it reads those files and writes
its own (`agent.log`, `agent_state.txt`…). `<commands>` is an optional file of
`console` commands (below), applied before it starts.

## The control channel (stdin and stdout)

One command per line; `OK …` or `ERR …` comes back, and `READY` once started.
Closing stdin stops the agent without the last will being sent by it (the
broker sends it).

| Command | Does |
|---|---|
| `relay open <module> <version>` | a homebrew says Hello on `bl:link` (PlayShelf, `playshelf`) |
| `relay publish <module> <sub> <retained\|volatile> <payload>` | it publishes `<module>/<sub>` |
| `relay close <module>` | its session ends |
| `relay shutdown`, `relay resume` | a manager asks the agent to leave the broker, or to come back |
| `pg open <version>`, `pg foreground <0\|1>`, `pg close` | PlayGuard's `pg:agent` session |
| `console <command>` | the made-up console, below |
| `crash` | exits at once: the broker sends the last will |

An order for a relaying homebrew comes out as `ORDER <module> <sub> <payload>`.

`console` commands: `limits <7 minutes, Sunday first, 65535 none>`,
`spent <seconds>`, `playing <hex id or 0>`, `waiting <hex id>`,
`game <hex id> <seconds today>`, `battery <percent>`, `docked <0|1>`,
`clock <posix>`, `unlocked <0|1>`, `alarm_only <0|1>`, `nickname <word>`,
`firmware <major.minor.micro>`, `emummc <0|1>`. Orders the agent carries out
(under the *auto* policy, with PlayGuard's `nro_state.txt` allowing writes)
change this model, and the next state says so.

## What is not the console's

Timer arithmetic, titles, icons and accounts are simplified: one console in
UTC, no account events, no icon cache. TLS and the checks thread (versions,
clock) are off (`check_versions=0` in `agent.conf`); `bl_tls` has no `ssl`
service here. The made-up SD card is as fast as a disk. Names, ids and numbers
are fictional.
