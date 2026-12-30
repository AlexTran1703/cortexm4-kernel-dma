#pragma once
#include <stdint.h>
#ifndef N_NETS
#define N_NETS 5
#endif
enum { CONV, DW, FC, ADD, MAXP, AVGP, SAVE, CONV2, SHORT };   /* CONV2: square 2-D input, side in d. SHORT: 1x1 stride-2 shortcut of the saved tensor, then add */
typedef struct { int32_t op, L, C, Lo, Co, k, s, d, pad, w, b, m, sh, mac; } layer_t;
typedef struct { int32_t n, bytes, in_bytes; const layer_t *l; const uint32_t *p; } net_t;
extern const net_t g_nets[N_NETS];
