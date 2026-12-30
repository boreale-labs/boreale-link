// agent_host — what differs between the agent's two hosts: the Atmosphère
// sysmodule (main.c is the program) and the Switch 2's kaiHEN plugin
// (host_kaihen.c is the program and runs agent_run).
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <switch.h>

// The agent's loop (main.c). On Atmosphère it is main() and never returns.
int agent_run(void);

#ifdef __SWITCH2__
// Private requests on a plugin's control session, as kaiHEN 1.0.0 sends them
// (HEN_PLUGIN_CONTROL_* in its libkaihen/include/kaihen/protocol.h; declared
// here since the devkit's header may be older).
#define AGENT_HEN_CREATE_SESSION 0
#define AGENT_HEN_REQUEST_EXIT   1
#define AGENT_HEN_APPLICATION    2

Handle agent_control_session(void);
void   agent_request_exit(void);
bool   agent_exit_requested(void);
#else
static inline bool agent_exit_requested(void) { return false; }
#endif
