/* Raw deflate for the blob. See inflate.c for why it exists and how the
   lookup tables avoid needing RAM of their own. */
#pragma once
#include <stdint.h>

/* use_tables 0 forces the canonical walk for every symbol. The output is
   identical either way, only slower -- the test harness runs both. */
int inflate_raw(uint8_t *out, uint32_t outlen, const uint8_t *in, uint32_t inlen,
                int use_tables);
