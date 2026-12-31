// The part of libnx that source/bl_tls.c calls, for its host test: the ssl
// service is faked in test.c. Result codes are built the way libnx does.
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef uint32_t u32;
typedef int32_t  s32;
typedef uint64_t u64;
typedef u32      Result;

typedef struct { u32 unused; } SslContext, SslConnection;

#define MAKERESULT(module, description) ((Result)(((module) & 0x1FF) | (((description) & 0x1FFF) << 9)))
#define R_FAILED(rc) ((rc) != 0)

enum { Module_Libnx = 345, LibnxError_BadInput = 1 };
enum { SslVersion_Auto = 1, SslCertificateFormat_Pem = 1, SslOptionType_DoNotCloseSocket = 0,
       SslIoMode_Blocking = 1, SslPollEvent_Read = 1 };

Result sslInitialize(u32 sessions);
void   sslExit(void);
Result sslCreateContext(SslContext *c, u32 version);
void   sslContextClose(SslContext *c);
Result sslContextImportServerPki(SslContext *c, const void *buf, u32 size, u32 format, u64 *id);
Result sslContextCreateConnection(SslContext *c, SslConnection *conn);
void   sslConnectionClose(SslConnection *c);
Result sslConnectionSetOption(SslConnection *c, u32 option, bool flag);
int    socketSslConnectionSetSocketDescriptor(SslConnection *c, int fd);
Result sslConnectionSetHostName(SslConnection *c, const char *name, u32 len);
Result sslConnectionSetIoMode(SslConnection *c, u32 mode);
Result sslConnectionDoHandshake(SslConnection *c, u32 *out_size, u32 *total, void *buf, u32 size);
Result sslConnectionGetVerifyCertError(SslConnection *c);
Result sslConnectionPending(SslConnection *c, s32 *out);
Result sslConnectionPoll(SslConnection *c, u32 in, u32 *out, u32 timeout);
Result sslConnectionRead(SslConnection *c, void *buf, u32 size, u32 *out);
Result sslConnectionWrite(SslConnection *c, const void *buf, u32 size, u32 *out);
