#pragma once
#include <stdint.h>
typedef struct { int32_t ih, iw, C, oh, ow, Co, kh, kw, sh, sw, ph, pw, dw, in_off, out_off, lo, hi; } pconv_t;
int pack_conv(const pconv_t *c, const int8_t *in, const int8_t *w, const int32_t *bias, const int32_t *mul, const int32_t *sh, int8_t *out, void *scratch);
