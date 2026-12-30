"""Write the test networks as C tables: python tools/gen_nets.py OUT.c OUT.json five|ch12|image2d [8]
Weights are pseudo-random (fixed seed), not trained: they serve timing and bit-exactness only.
A last argument of 8 stores convolution weights in the interleaved layout read by fw/kernel_pack.c."""
import json, math, sys
import numpy as np

CONV, DW, FC, ADD, MAXP, AVGP, SAVE, CONV2, SHORT = range(9)                 # as in fw/nets.h
def conv(o, k, s=1, d=1): return (CONV, o, k, s, d)                           # outputs, length, stride, dilation
def conv2(o, k=3, s=1): return (CONV2, o, k, s, 1)
def dw(k): return (DW, 0, k, 1, 1)
def pool(k): return (MAXP, 0, k, k, 1)
def fc(o): return (FC, o, 1, 1, 1)
def short(o): return (SHORT, o, 1, 2, 1)
SAVE_, ADD_, GAP = (SAVE, 0, 1, 1, 1), (ADD, 0, 1, 1, 1), (AVGP, 0, 0, 1, 1)

SETS = {                                                                      # name: (samples, channels, layers)
 "five": {
  "cnn":    (128, 9, [conv(32,5), pool(2), conv(64,5), pool(2), conv(64,3), GAP, fc(6)]),
  "dscnn":  (128, 9, [conv(48,5,2)] + [dw(5), conv(48,1)] * 4 + [GAP, fc(6)]),
  "resnet": (256, 1, [conv(16,7,2), SAVE_, conv(16,5), conv(16,5), ADD_, conv(32,5,2), SAVE_, conv(32,3), conv(32,3), ADD_, GAP, fc(5)]),
  "tcn":    (128, 9, [conv(24,1)] + [x for d in (1, 2, 4, 8) for x in (SAVE_, conv(24,3,1,d), ADD_)] + [GAP, fc(6)]),
  "fcae":   (1, 128, [fc(128), fc(64), fc(8), fc(64), fc(128), fc(128)])},
 "ch12": {"ch12": (256, 12, [conv(32,7,2), pool(2), conv(32,5), pool(2), conv(64,3), GAP, fc(6)])},
 "image2d": {"image2d": (1024, 3, [conv2(16), SAVE_, conv2(16), conv2(16), ADD_, SAVE_, conv2(32,3,2), conv2(32), short(32),
                                   SAVE_, conv2(64,3,2), conv2(64), short(64), GAP, fc(10)])},
}

def quant(n):                                                                 # keep the output standard deviation near 40 LSB
    m, e = math.frexp(1 / (math.sqrt(n) * 73.0))
    return int(m * (1 << 31)), e

def interleave(a, Co):                                                        # f0 g0 f2 g2 | f1 g1 f3 g3 for each pair of filters f, g
    a = a.reshape(Co, -1)
    a = np.pad(a, ((0, Co % 2), (0, -a.shape[1] % 4)))
    a = a.reshape(a.shape[0] // 2, 2, -1, 4)[..., [0, 2, 1, 3]]               # pair, filter, step, tap
    return a.reshape(a.shape[0], 2, -1, 2, 2).transpose(0, 2, 3, 4, 1).copy().ravel()

def build(L, C, layers, packed, rng):
    blob, rows = bytearray(), []
    def put(a):
        while len(blob) % (16 if a.dtype == np.int8 else 4): blob.append(0)
        o = len(blob); blob.extend(a.tobytes()); return o
    for op, o, k, s, d in layers:
        w = b = m = sh = mac = pad = 0; Lo, Co = L, C
        if op == AVGP and not k: k, Lo = L, 1
        elif op in (MAXP, AVGP): Lo = L // k
        if op in (CONV2, SHORT):                                              # square input, side in d; SHORT reads the larger saved tensor
            H = math.isqrt(L); d = H if op == CONV2 else H * s; side = (d + s - 1) // s
            Lo = side * side; Co = o; pad = max(0, ((side - 1) * s + k - d) // 2)
        if op in (CONV, DW):
            Lo = (L + s - 1) // s; pad = max(0, ((Lo - 1) * s + (k - 1) * d + 1 - L) // 2); Co = o if op == CONV else C
        if op == FC: Co, Lo = o, 1
        if op in (CONV, DW, FC, CONV2, SHORT):
            fan = {CONV: k * C, DW: k, FC: L * C, CONV2: k * k * C, SHORT: k * k * C // 2}[op]
            q = quant(fan); x = rng.integers(-127, 128, fan * Co, dtype=np.int8)
            w = put(interleave(x, Co) if packed and op in (CONV, CONV2, SHORT) else x)
            b, m, sh = (put(np.full(Co, v, np.int32)) for v in (64, *q)); mac = fan * Co * Lo
        rows.append((op, L, C if op != SHORT else C // 2, Lo, Co, k, s, d, pad, w, b, m, sh, mac)); L, C = Lo, Co
    while len(blob) % 4: blob.append(0)
    return blob, rows

if __name__ == "__main__":
    nets, packed, rng = SETS[sys.argv[3]], sys.argv[4:] == ["8"], np.random.default_rng(1)
    out, table, info = ['#include "nets.h"\n'], [], []
    for n, (L, C, layers) in nets.items():
        blob, rows = build(L, C, layers, packed, rng); words = np.frombuffer(bytes(blob), np.uint32)
        out.append(f"static const uint32_t __attribute__((aligned(16))) {n}_p[{len(words)}]={{{','.join(map(hex, words))}}};\n")
        out.append(f"static const layer_t {n}_l[]={{{','.join('{' + ','.join(map(str, r)) + '}' for r in rows)}}};\n")
        table.append(f"{{{len(rows)},{len(blob)},{L * C},{n}_l,{n}_p}}")
        info.append(dict(name=n, layers=len(rows), param_bytes=len(blob), macs=sum(r[-1] for r in rows)))
    out.append(f"const net_t g_nets[N_NETS]={{{','.join(table)}}};\n")
    open(sys.argv[1], "w").write("".join(out)); json.dump(info, open(sys.argv[2], "w"), indent=1)
