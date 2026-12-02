// sync_relay — the homebrews that relay their documents through the agent
// (bl:link), as `capabilities` lists them while their session is open. A header
// of its own, with nothing else in it: the engine and the state's builders both
// need the type, and the app's classes share names with the rest of the sync
// headers.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// The longest version a homebrew or the agent carries, with its NUL: a full
// build ("1.10.0-dev.12345+abcdef0") is 24 characters. The IPC messages' own
// fields keep their first, shorter size (AGENT_WIRE_VERSION_MAX): the whole
// version travels apart (agent_ipc.h, bl_relay.h).
#define SYNC_VERSION_MAX 48

// A relayed module: its name and its homebrew's version only, its documents
// carry their own `schema`.
typedef struct {
    char name[33];       // boreale-link's BL_APP_MODULE_MAX
    char version[SYNC_VERSION_MAX];
} SyncRelayModule;

#ifdef __cplusplus
}
#endif
