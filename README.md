<div align="center">

<img src=".github/readme/banner.png" alt="boreale-link" width="100%">

### boreale-link — The shared link for Boréale homebrews.

**MQTT · TLS · homebrew · library**

[![CI](https://github.com/boreale-labs/boreale-link/actions/workflows/ci.yaml/badge.svg?branch=main)](https://github.com/boreale-labs/boreale-link/actions/workflows/ci.yaml?query=branch%3Amain)
[![latest release](https://img.shields.io/badge/dynamic/json?url=https%3A%2F%2Fraw.githubusercontent.com%2Fboreale-labs%2Fboreale-link%2Fmain%2F.release-please-manifest.json&query=%24%5B%27.%27%5D&prefix=v&label=release&color=blue)](https://github.com/boreale-labs/boreale-link/releases/latest)
[![license: GPLv3](https://img.shields.io/badge/license-GPLv3-blue.svg)](LICENSE)

[**Releases**](https://github.com/boreale-labs/boreale-link/releases) ·
[**Documentation**](docs/reference.md) ·
[**Using&nbsp;it**](#-use-it-in-your-homebrew) ·
[**Changelog**](CHANGELOG.md)

</div>

---

The remote link the Boréale homebrews share: an MQTT 5.0 / 3.1.1 client, the
session with the broker, TLS through the Switch's own `ssl` service, a JSON
writer and the reader of the small `key=value` files. Written in C, with no
allocation and no thread of its own, so the same code runs in an app and in
a sysmodule with a static heap.

It knows nothing of any homebrew in particular: what goes over the link (the
documents, the orders, the Home Assistant discovery) belongs to the homebrew
that uses it. [PlayGuard](https://github.com/boreale-labs/PlayGuard) is the first
of them; this code comes from its `source/link/`.

## ✨ Features

- 📡 **MQTT 5.0 and 3.1.1** — a small client over any byte stream, with a last will and a fallback from 5.0 to 3.1.1.
- 🔒 **TLS on the console** — through the Switch's own `ssl` service, with an optional private certificate authority.
- 🔁 **A session that holds** — `online` / `offline` availability, growing pauses between attempts, a console that slept past the keep-alive.
- 🧾 **JSON and `key=value`** — a writer into a fixed buffer, a reader without allocation, and files that keep the keys a version does not know.
- 🤝 **Shared files** — the broker's settings, the look, the registry of the installed homebrews, the update check, the shared bell and the cache of icons, all under `config/boreale/`.
- 🛰️ **The shared agent** — the background sysmodule of the remote link, built from `agent/`.

## 📦 Use it in your homebrew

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

## 📖 Documentation

[`docs/reference.md`](docs/reference.md) lists every module and file, the
shared `config/boreale/` files with their `schema` rules, the agent's checks and
journal, and the tests. [`agent/README.md`](agent/README.md) covers the agent
sysmodule.

## 🤝 Contributing

[`CONTRIBUTING.md`](CONTRIBUTING.md) has the build, the tests and the rules for
pull requests; [`SECURITY.md`](SECURITY.md) says how to report a vulnerability
privately. Releases are cut by release-please, see the [changelog](CHANGELOG.md).
Commits follow [Conventional Commits](https://www.conventionalcommits.org/).

```sh
make test   # the host tests, with the address and undefined-behaviour sanitizers
```

## 🧭 How it's made

[![Human-led, AI-assisted](https://raw.githubusercontent.com/boreale-labs/boreale/main/branding/badge-ai.svg)](https://boreale.dev/how/?utm_source=github&utm_medium=readme)

boreale-link is built by [JigSawFr](https://github.com/JigSawFr), a full-stack
engineer who has shipped production software for years, with AI coding
assistants as part of the toolbox.

- **I decide**: architecture, scope, what ships and what doesn't.
- **AI helps write**: first drafts of code and tests, docs, and the translations.
- **I review everything**: every change is read, tested (on a real console when it touches
  the console) and signed before it reaches `main`.

Nothing in the library calls an AI service. More on [boreale.dev](https://boreale.dev/how/?utm_source=github&utm_medium=readme).

## 📜 License and credits

GPLv3 or later (see [LICENSE](LICENSE)).

This project is not affiliated with or endorsed by Nintendo.
