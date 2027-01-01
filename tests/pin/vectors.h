// Lantern's spec/vectors/spki.json (SPEC.md § 5.3), MIT: certificates and the
// SHA-256 of their keys, fictional.
static const struct { const char *pem, *spki; } SPKI_VECTORS[] = {
    { "-----BEGIN CERTIFICATE-----\n"
      "MIIBozCCAUigAwIBAgIUHj9M3/7TuLOzZRLT41v0H9JIQP4wCgYIKoZIzj0EAwIw\n"
      "HjEcMBoGA1UEAwwTTGFudGVybiB0ZXN0IHZlY3RvcjAeFw0yNjEwMzAxNDU3NTla\n"
      "Fw0zNjEwMjcxNDU3NTlaMB4xHDAaBgNVBAMME0xhbnRlcm4gdGVzdCB2ZWN0b3Iw\n"
      "WTATBgcqhkjOPQIBBggqhkjOPQMBBwNCAARFB0VtTFU4S8AgnfEdKdhaRNF8cYje\n"
      "/ND+fEIg5z2BGpBmoIYR4cu5WObK5R+jjuLXLi2Mlv0RCSA2pN5wy/qVo2QwYjAd\n"
      "BgNVHQ4EFgQUMTpMx3jet3eMPjZy1dt/p0hmBoIwHwYDVR0jBBgwFoAUMTpMx3je\n"
      "t3eMPjZy1dt/p0hmBoIwDwYDVR0TAQH/BAUwAwEB/zAPBgNVHREECDAGhwTAAAIK\n"
      "MAoGCCqGSM49BAMCA0kAMEYCIQDwZg4jJjfInDyQcE9rzRQT2FTXxi0zcOxRwSpG\n"
      "JvD7vwIhANQA72YSs8gRFMdMKRp1KPGE3RQlhLiZh53nIuzbBcUU\n"
      "-----END CERTIFICATE-----\n",
      "79315e024cf7f6e0f2553884fd098ac59df2e2a72f139d8e03b6ee62a2d13fd0" },
    { "-----BEGIN CERTIFICATE-----\n"
      "MIIDLjCCAhagAwIBAgIUNvh8ZtJfdCC7lcWxPyOjXizQquMwDQYJKoZIhvcNAQEL\n"
      "BQAwHjEcMBoGA1UEAwwTTGFudGVybiB0ZXN0IHZlY3RvcjAeFw0yNjEwMzAxNDU3\n"
      "NTlaFw0zNjEwMjcxNDU3NTlaMB4xHDAaBgNVBAMME0xhbnRlcm4gdGVzdCB2ZWN0\n"
      "b3IwggEiMA0GCSqGSIb3DQEBAQUAA4IBDwAwggEKAoIBAQCtUcW2wNDxKeaesyFr\n"
      "lwGuTBueYk2mTcXIoHtL6zm0g6ArxvnBYobnGkXhRLUHh0rmg1hF+yU8yF0nraVR\n"
      "lLFp2EoU2z2f0Hf7CfsM5zHsjvtECnDJTZsOlRrc+FJAbDfeFjAGg6yeJRGAX5A/\n"
      "mXIwWoN4Y53qGxBG8ykFMWUbLmQAzS+vpAAsrOqiBdxlwz7+BMaoYM/MpHEVwTQY\n"
      "5HIzGorxbqzD6OAmls0GL2rp1b1DfDu4cIorcl9rReaUymLakSNLmJTK8JxZ9AdP\n"
      "JzGbNSMvR55KGk8XxZUKiXNBM/V12GHy5IUYW3A263PpZYNS28HSLZnqHwYSI4vy\n"
      "UZuPAgMBAAGjZDBiMB0GA1UdDgQWBBRdy3Jbkcv9euCxs8pB4x4ZofSDAzAfBgNV\n"
      "HSMEGDAWgBRdy3Jbkcv9euCxs8pB4x4ZofSDAzAPBgNVHRMBAf8EBTADAQH/MA8G\n"
      "A1UdEQQIMAaHBMAAAgowDQYJKoZIhvcNAQELBQADggEBAFFPty4ZFQcSYgQq3JKc\n"
      "2thwf6ANfcpXzlV9Ul9zdnq8wvvcBFO4O/HQArePPnvGp6f/Zb9/N8InbeX6ijCr\n"
      "eG6hDIfs6ToWiO6Eo1nTs9saXRKTo81HP26eKEMfQdAesBFROKNEQnEjhW2Gn2yg\n"
      "oiBfV44BBKbn+If0zH7O5ZggAE7gqU/F3bARbGskkMbPbvrh1JmkpJobtUsoQTdn\n"
      "Por3j+vNgDP54arBd6N2/cNH3bCPZq0Z8Z4Tx2/V/asr0tTlEatddgqq9etaQDk0\n"
      "OGUB6ybOedmpYTZaVRVk3L8Uu8dBek97pdnMV2x83Lku0kUKgVN6Kp83XwYHAaSX\n"
      "FEo=\n"
      "-----END CERTIFICATE-----\n",
      "fb14c07979adbc0e402b9a854c8cbac99dd5cbb85246aed42a9219f267c34705" },
};
