/* The rescue proof's format number (rescue.h): what the MAC covers and how it is
 * keyed say it, byte for byte as the modules already installed write them. The
 * rest of rescue.c is tested by PlayGuard (tests/rescue). */
#include <string.h>

#include "check.h"
#include "rescue.h"

static char   s_first[64];   // the first call's message: the label and the PIN
static size_t s_first_len;

static void fake_hmac(void *dst, const void *key, size_t key_size, const void *msg, size_t size)
{
    (void)key;
    (void)key_size;
    if (s_first_len == 0 && size < sizeof(s_first)) {
        memcpy(s_first, msg, size);
        s_first_len = size;
    }
    memset(dst, 0x5A, RESCUE_MAC_SIZE);
}

int main(void)
{
    CHECK(RESCUE_PROOF_FORMAT == 2);

    const RescueReport r = { .mode = RescueMode_Unlock, .result = RescueResult_Ok, .unlocks = 1 };
    const uint8_t      nonce[RESCUE_NONCE_SIZE] = { 0x01, 0xAB };
    char               msg[256];
    const size_t       n = rescue_mac_message(&r, nonce, msg, sizeof(msg));
    const char         head[] = "playguard-rescue/2\nnonce=01ab0000000000000000000000000000\nmode=unlock\n";
    CHECK(n > strlen(head) && strncmp(msg, head, strlen(head)) == 0);

    const uint8_t secret[RESCUE_SECRET_SIZE] = { 1 };
    uint8_t       mac[RESCUE_MAC_SIZE];
    CHECK(rescue_proof_mac(fake_hmac, secret, "1234", 4, msg, n, mac));
    const char key[] = "playguard-rescue-key/2\n1234";
    CHECK(s_first_len == strlen(key) && memcmp(s_first, key, s_first_len) == 0);

    return CHECK_DONE("rescue");
}
