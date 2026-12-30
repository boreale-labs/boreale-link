// Stands in for boreale-kit's core/nx_types.h (libnx's integer types and Result) so the agent's
// IPC code builds on the host: the kit is not in this repository.
#pragma once
#include <stdint.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;
typedef u32 Result;

// Result codes of boreale-kit's core/nx_types.h.
#define NXM_MODULE 400u
#define R_SUCCEEDED(rc) ((rc) == 0)
#define R_FAILED(rc)    ((rc) != 0)
#define NXM_RESULT(desc) ((Result)((NXM_MODULE & 0x1FFu) | (((u32)(desc) & 0x1FFFu) << 9)))
#define NXM_RC_READ_ONLY            NXM_RESULT(1)
#define NXM_RC_WRITE_GATED          NXM_RESULT(2)
#define NXM_RC_FW_UNSUPPORTED       NXM_RESULT(3)
#define NXM_RC_UNLOCK_NOT_EFFECTIVE NXM_RESULT(4)
#define NXM_RC_NOT_CUSTOM           NXM_RESULT(5)
#define NXM_RC_INVALID_ARGUMENT     NXM_RESULT(6)
#define NXM_RC_AUTOCORRECT_OFF      NXM_RESULT(7)
#define NXM_RC_STATE_UNKNOWN        NXM_RESULT(8)
#define NXM_RC_NOT_CONFIRMED        NXM_RESULT(9)
#define NXM_RC_NO_PIN               NXM_RESULT(10)
#define NXM_RC_RELOCK_FAILED        NXM_RESULT(11)
#define NXM_RC_NOT_APPLIED          NXM_RESULT(12)
#define NXM_RC_NOT_SAVED            NXM_RESULT(13)
#define NXM_RC_PT_NOT_UNDERSTOOD    NXM_RESULT(14)
#define NXM_RC_CANCELLED            NXM_RESULT(15)
#define NXM_RESULT_DESC(rc)         (((rc) >> 9) & 0x1FFFu)
