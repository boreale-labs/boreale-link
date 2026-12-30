// outbox_platform — what agent_outbox asks of the console: the key the apps
// seal their access with, the SHA-256 and the random of libnx.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <switch.h>

#include "agent_outbox.h"
#include "device_key.h"

static bool console_key(uint8_t key[16])
{
    return R_SUCCEEDED(device_key_of(BOREALE_KEY, key));
}

static void random_bytes(void *dst, size_t len) { randomGet(dst, len); }

void agent_outbox_platform(AgentOutboxEnv *env)
{
    env->crypto = &sealed_crypto_nx;
    env->sha256 = sha256CalculateHash;
    env->console_key = console_key;
    env->random = random_bytes;
}
