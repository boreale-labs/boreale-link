// host_kaihen — the agent as a kaiHEN plugin (Switch 2). There is no
// Atmosphère there: no boot2, no service registration, no service_access list.
// kaiHEN starts the process, hands it the service manager and the SD card's
// file system, and lists it by its folder's name for the homebrews to open
// (agent_ipc.c answers them). Stopped from HEN, it goes offline and leaves.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <switch.h>
#include <kaihen/plugin.h>

#include "agent_host.h"

// The main thread's stack is what the plugin launcher gives: the loop gets the
// sysmodule's own (boreale-link.json's main_thread_stack_size).
#define LOOP_STACK_SIZE 0x10000
#define LOOP_PRIORITY   0x2C

size_t __nx_heap_size = 0x400000;   // as main.c's INNER_HEAP_SIZE
void __appInit(void) {}
void __appExit(void) {}

static Handle s_control = INVALID_HANDLE;
static volatile bool s_exit;
static Thread s_loop;

Handle agent_control_session(void) { return s_control; }
void agent_request_exit(void) { __atomic_store_n(&s_exit, true, __ATOMIC_RELEASE); }
bool agent_exit_requested(void) { return __atomic_load_n(&s_exit, __ATOMIC_ACQUIRE); }

static void loop(void *arg)
{
    (void)arg;
    agent_run();
}

// The firmware set:sys reports, which the service layer gates commands on.
static void firmware(void)
{
    if (R_FAILED(setsysInitialize())) return;
    SetSysFirmwareVersion fw;
    if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw))) hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
    setsysExit();
}

int main(void)
{
    Handle ready = INVALID_HANDLE;
    if (R_FAILED(pluginRuntimeInitializeWithService(&ready, &s_control))) return 0;
    const bool fs = R_SUCCEEDED(fsInitialize());
    if (fs) {
        firmware();
        timeInitialize();
    }
    svcSignalEvent(ready);   // within 5 s, or HEN does not list the plugin

    if (fs && R_SUCCEEDED(threadCreate(&s_loop, loop, NULL, NULL, LOOP_STACK_SIZE, LOOP_PRIORITY, -2))) {
        if (R_SUCCEEDED(threadStart(&s_loop))) threadWaitForExit(&s_loop);
    }
    // The other threads (IPC, checks, life marks) may be inside a call: the
    // process ends here, under them, once the card holds what was written.
    fsdevUnmountAll();
    svcExitProcess();
}
