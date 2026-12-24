// bl_console_id: see bl_console_id.h.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "bl_console_id.h"

#include <string.h>

// ---- SHA-256 (FIPS 180-4), one shot, no allocation ----

static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void block(uint32_t h[8], const uint8_t p[64])
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        const uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
        const uint32_t t1 = hh + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        const uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

// `len` below 56 (one block after padding): all this file hashes is 37 bytes.
static void sha256_short(const uint8_t *msg, size_t len, uint8_t out[32])
{
    uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    uint8_t p[64] = { 0 };
    memcpy(p, msg, len);
    p[len] = 0x80;
    const uint64_t bits = (uint64_t)len * 8;
    for (int i = 0; i < 8; i++) p[63 - i] = (uint8_t)(bits >> (8 * i));
    block(h, p);
    for (int i = 0; i < 8; i++) {
        out[i * 4] = (uint8_t)(h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)h[i];
    }
}

// ---- the id ----

static const char TAG[] = "boreale/console-id/1";   // 20 bytes; a new derivation bumps the number

static bool id_valid(const char *id)
{
    if (!id || strlen(id) != BL_CONSOLE_ID_LEN) return false;
    for (const char *p = id; *p; p++)
        if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f'))) return false;
    return true;
}

bool bl_console_author_usable(const uint8_t author[BL_CONSOLE_AUTHOR_SIZE])
{
    if (!author) return false;
    for (size_t i = 1; i < BL_CONSOLE_AUTHOR_SIZE; i++)
        if (author[i] != author[0]) return true;
    return false;
}

bool bl_console_id_derive(const uint8_t author[BL_CONSOLE_AUTHOR_SIZE], char out[BL_CONSOLE_ID_LEN + 1])
{
    out[0] = '\0';
    if (!bl_console_author_usable(author)) return false;
    uint8_t msg[sizeof(TAG) + BL_CONSOLE_AUTHOR_SIZE];   // the tag, its NUL, the author id
    memcpy(msg, TAG, sizeof(TAG));
    memcpy(msg + sizeof(TAG), author, BL_CONSOLE_AUTHOR_SIZE);
    uint8_t digest[32];
    sha256_short(msg, sizeof(msg), digest);
    static const char HEX[] = "0123456789abcdef";
    for (int i = 0; i < 4; i++) {
        out[i * 2] = HEX[digest[i] >> 4];
        out[i * 2 + 1] = HEX[digest[i] & 15];
    }
    out[BL_CONSOLE_ID_LEN] = '\0';
    memset(digest, 0, sizeof(digest));
    memset(msg, 0, sizeof(msg));
    return true;
}

void bl_console_id_resolve(const char *stored, const uint8_t *author, BlConsoleId *out)
{
    memset(out, 0, sizeof(*out));
    const bool have_stored = id_valid(stored);
    if (author && bl_console_id_derive(author, out->id)) {
        out->source = BlConsoleIdSource_Nand;
        if (have_stored && strcmp(stored, out->id)) memcpy(out->former, stored, BL_CONSOLE_ID_LEN + 1);
        return;
    }
    if (have_stored) {
        out->source = BlConsoleIdSource_Stored;
        memcpy(out->id, stored, BL_CONSOLE_ID_LEN + 1);
    }
}

bool bl_console_id_same(const BlConsoleId *a, const BlConsoleId *b)
{
    return a->source == b->source && !strcmp(a->id, b->id) && !strcmp(a->former, b->former);
}

const char *bl_console_id_source_name(BlConsoleIdSource s)
{
    return s == BlConsoleIdSource_Nand ? "nand" : s == BlConsoleIdSource_Stored ? "stored" : "none";
}
