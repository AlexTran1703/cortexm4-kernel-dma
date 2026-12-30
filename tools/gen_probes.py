"""Load probes of Fig. 1(d): python tools/gen_probes.py OUT.c OUT.h OUT.json
S = LDR, s = further word of the same LDM, . = one ADD. All loads read SRAM."""
import json, sys
P = [s + "." * g for s in ("SSSS", "Ssss") for g in (2, 3, 6)]
out = ['#include "probes.h"\n']
for i, p in enumerate(P):
    n = max(1, 96 // len(p)); b = []; k = 0
    for _ in range(n):
        if "s" in p: b.append("ldmia.w r0, {r4, r5, r6, r8}")
        else:
            for _ in range(4): b.append(f"ldr.w {('r4', 'r5', 'r6')[k % 3]}, [r0, #{4 * (k % 16)}]"); k += 1
        b += ["add.w r7, r7, #1"] * p.count(".")
    body = "\\n ".join(b)
    out.append(f'__attribute__((naked,aligned(16))) static void p{i}(void*s,const void*w,uint32_t step,uint32_t n){{__asm volatile("push {{r4-r8}}\\n .balign 16\\n1: {body}\\n subs r3, #1\\n bne 1b\\n pop {{r4-r8}}\\n bx lr");}}\n')
out.append("const probe_t g_probes[]={" + ",".join(f"{{p{i},0}}" for i in range(len(P))) + "};\n")
open(sys.argv[1], "w").write("".join(out)); json.dump(P, open(sys.argv[3], "w"))
open(sys.argv[2], "w").write("#pragma once\n#include <stdint.h>\ntypedef struct { void (*f)(void *, const void *, uint32_t, uint32_t); uint32_t step; } probe_t;\n"
                             f"#define N_PROBES {len(P)}\nextern const probe_t g_probes[N_PROBES];\n")
