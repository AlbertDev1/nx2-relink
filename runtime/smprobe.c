// <folder>/smprobe: which of the graphics services the console's own sm: gives this process, asked before the game starts, and
// that is all this run does. sm: answers a name in one of three ways: "not allowed" at once (result 1015) when the title this
// program was started over may not have it; a session, when it may and the service is there; and no answer at all, the request
// kept waiting, when it may but no service of that name has been registered. A Switch game's port started over a Switch game
// asked for "nvdrv" and was never answered (2026-11-28): which of the three that was, and what the other names get, is what
// this is to tell.
// The names are asked one after the other on one session of the real sm: (not the proxy the homebrew loader hands out: a name
// it doesn't know keeps it waiting for good), from a thread of their own, each waited for 3 s; one that isn't answered ends the
// asking (the session is busy with it), and keeps only that thread and session, which the process's end closes. ("nvdrv", which
// wasn't answered, is asked last. A session of sm: each name, as it first was, ran out: 10801 from the second on.)
#include <stdio.h>
#include <string.h>
#include <switch.h>

#include "nx2.h"

static const char *const names[] = {"nvdrv:a", "nvdrv:s", "nvdrv:t", "nvmemp", "nvgem:c", "nvgem:cd", "nvdbg:d", "gsv", "gsv:u", "gsv:a",
                                    "gsv:s",   "gsv1",    "nvsrv",   "nvsrv:a", "vi:u",   "vi:s",     "vi:m",    "vi2:u", "lm",   "nvdrv"};
enum { NAMES = sizeof names / sizeof *names };
static volatile int asked_up_to = -1, answered_up_to = -1;
static volatile Result answers[NAMES];

static void probe_all(void *arg) {
    (void)arg;
    Handle smh = 0;
    Result rc = svcConnectToNamedPort(&smh, "sm:");
    if (R_SUCCEEDED(rc)) {
        Service sm;
        serviceCreate(&sm, smh);
        const u64 zero = 0;
        rc = serviceDispatchIn(&sm, 0, zero, .in_send_pid = true);  // RegisterClient
    }
    if (R_FAILED(rc)) {
        answers[0] = rc, asked_up_to = NAMES, answered_up_to = NAMES;  // (no session: said once, below)
        return;
    }
    Service sm;
    serviceCreate(&sm, smh);
    for (int k = 0; k < NAMES; k++) {
        Handle got = 0;
        asked_up_to = k;
        const SmServiceName name = smEncodeName(names[k]);
        const Result r = serviceDispatchIn(&sm, 1, name, .out_handle_attrs = {SfOutHandleAttr_HipcMove}, .out_handles = &got);  // GetServiceHandle
        if (got) svcCloseHandle(got);
        answers[k] = r, answered_up_to = k;
    }
    svcCloseHandle(smh);
}

void nx2_sm_probe(void) {
    static Thread thread;
    nx2_log("[smprobe] graphics services asked of the console's own sm:, %d names, each given 3 s\n", (s64)NAMES);
    nx2_log_flush();
    if (R_FAILED(threadCreate(&thread, probe_all, NULL, NULL, 0x4000, 0x2C, -2)) || R_FAILED(threadStart(&thread))) {
        nx2_log("[smprobe] no thread to ask from\n");
        return;
    }
    for (int t = 0; t < 30 && answered_up_to < 0; t++) svcSleepThread(100000000ull);
    if (answered_up_to == NAMES) {
        nx2_log("[smprobe] no session of sm: to be had: %x\n", (u64)answers[0]);
        nx2_log_flush();
        return;
    }
    for (int k = 0; k < NAMES; k++) {
        for (int t = 0; t < 30 && answered_up_to < k; t++) svcSleepThread(100000000ull);
        if (answered_up_to < k) {
            nx2_log("[smprobe] %s: NO ANSWER in 3 s (allowed, and nothing of that name registered); the names after it aren't asked\n", names[k]);
            break;
        }
        const Result r = answers[k];
        if (R_SUCCEEDED(r)) nx2_log("[smprobe] %s: GIVEN (a session; closed again)\n", names[k]);
        else if ((r & 0x3FFFFF) == 0x1015) nx2_log("[smprobe] %s: not allowed\n", names[k]);
        else nx2_log("[smprobe] %s: %x\n", names[k], (u64)r);
        nx2_log_flush();
    }
    nx2_log("[smprobe] done\n");
    nx2_log_flush();
}
