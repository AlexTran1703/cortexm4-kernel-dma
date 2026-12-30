"""Build, flash and measure. Results go to results/EXPERIMENT_KERNEL.json, or to the folder given by --out.
  python tools/run.py stress packed          one measurement
  python tools/run.py stress                 all kernels of one experiment
  python tools/run.py all                    everything except stai (needs ST Edge AI, see README.md)
  python tools/run.py --build-only all       compile only
EXPERIMENT: stress copy stream wear fifofull scen image2d | probe equal stai"""
import argparse, json, os, pathlib, struct, subprocess, sys, time
import board as b

# experiment: (network set, compiler options, kernels)
EXP = {
 "stress":   ("five",    "",                          ("cmsis", "reuse", "packed", "packed_split")),   # Tables 2 and 3
 "copy":     ("five",    "-DIOX=1",                   ("cmsis", "reuse", "packed")),                   # Fig. 2(a), 2(b), Table 4
 "stream":   ("five",    "-DIOX=2",                   ("cmsis", "reuse", "packed")),                   # Fig. 2(c), Table 4
 "wear":     ("ch12",    "-DIOX=3 -DN_NETS=1",        ("cmsis", "reuse", "packed")),                   # Table 5
 "fifofull": ("five",    "-DIOX=2 -DWFTH=3",          ("cmsis", "packed")),                            # FIFO threshold, Sec. IV
 "scen":     ("ch12",    "-DSCEN -DN_NETS=1",         ("cmsis", "reuse", "packed")),                   # streams without display, Sec. VI
 "image2d":  ("image2d", "-DWELL -DN_NETS=1",         ("cmsis", "packed")),                            # 2-D network, Sec. III
}

def make(d, target, *opts):
    d.mkdir(parents=True, exist_ok=True)
    r = subprocess.run(["make", "-j4", f"B={d.relative_to(b.ROOT).as_posix()}", *opts, f"{d.relative_to(b.ROOT).as_posix()}/{target}"], cwd=b.ROOT, capture_output=True, text=True, errors="replace")
    (d / "make.log").write_text(r.stdout + r.stderr, encoding="utf8")
    if r.returncode: sys.exit(f"build failed, see {d / 'make.log'}\n{r.stderr[-1500:]}")
    return d / target

def bench(elf, info):
    base, size = b.symbol(elf, "R"); b.flash(elf); out = {"nets": {}}; t0 = time.time()
    for n, net in enumerate(info):
        while True:
            time.sleep(.3); d = b.read(base, size, elf.parent); magic, ready, _, nc, reps, fault = struct.unpack_from("<6I", d)
            if fault or time.time() - t0 > 240: sys.exit(f"{net['name']}: magic {magic:x}, ready {ready}, fault {fault}, {time.time() - t0:.0f} s")
            if magic == 0xCA1F0411 and ready == n + 1: break
        out["cfg"] = [dict(zip(("w_sram", "alias", "art", "traffic", "period"), struct.unpack_from("<4BI", d, 24 + 8 * i))) for i in range(nc)]
        rows = []
        for i in range(nc):
            v = struct.unpack_from("<22I", d, 24 + 8 * nc + 88 * i)
            rows.append(dict(min=v[0], max=v[1], mean=v[2] / reps, hash=v[3], items=v[4], dma_cyc=v[5], ext=v[6:]))
        out["reps"] = reps; out["nets"][net["name"]] = rows; b.cli("-w32", hex(base + 8), hex(n + 1))     # acknowledge: next network
        print(f"  {net['name']} {time.time() - t0:.0f} s, output hashes: {len({r['hash'] for r in rows if r['mean']})}", flush=True)
    return out

def probe(elf):
    P = json.load(open(elf.parent / "probes.json")); T = ["idle", "copy", "burst", "sram_periph", "flash_periph", "flash_sram", "paced12"]
    v = struct.unpack(f"<{len(P) * 28}I", b.wait(elf, "Q", 0xCA1F0412)[8:]); r = {}
    for i, p in enumerate(P): r[p] = [v[i * 28 + 2 * t] / (max(1, 96 // len(p)) * 300) for t in range(7)]
    for p, c in r.items(): print(f"  {p:12} idle {c[0]:.2f} cycles, added by copy {c[1] - c[0]:.2f}, by burst x4 copy {c[2] - c[0]:.2f}")
    return dict(traffic=T, cycles=r)

def equal(elf):
    v = struct.unpack_from("<4I", b.wait(elf, "T", 0xCA1F0411)); print(f"  random layers compared {v[1]}, different {v[2]}, skipped (too large) {v[3]}"); return dict(compared=v[1], different=v[2], skipped=v[3])

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("experiment", choices=[*EXP, "probe", "equal", "stai", "all"]); p.add_argument("kernel", nargs="?")
    p.add_argument("--build-only", action="store_true"); p.add_argument("--out", default="results"); a = p.parse_args()
    out = b.ROOT / a.out; out.mkdir(parents=True, exist_ok=True)
    def save(n, d): json.dump(d, open(out / f"{n}.json", "w"), separators=(",", ":"))
    for e in ([*EXP, "probe", "equal"] if a.experiment == "all" else [a.experiment]):
        if e in EXP:
            nets, opts, kernels = EXP[e]
            if a.kernel and a.kernel not in kernels: sys.exit(f"{e} has kernels {kernels}")
            for k in [a.kernel] if a.kernel else kernels:
                d = b.ROOT / "build" / f"{e}_{k}"; print(f"{e} {k}", flush=True); elf = make(d, "bench.elf", f"KERNEL={k}", f"NETSET={nets}", f"EXTRA={opts}")
                if not a.build_only: save(f"{e}_{k}", bench(elf, json.load(open(d / "nets.json"))))
        elif e == "probe":
            print(e); elf = make(b.ROOT / "build/probe", "probe.elf", "EXTRA=-DPROBE")
            if not a.build_only: save("probe", probe(elf))
        elif e == "equal":                                                    # both 2x3 kernels against CMSIS-NN, on random layers
            for k in ("equal", "equal_reuse"):
                print(k); elf = make(b.ROOT / "build" / k, "equal.elf", f"KERNEL={k}")
                if not a.build_only: equal(elf)
        else:
            r = {}
            for n in ("cnn", "ch12", "image2d"):
                print(e, n); elf = make(b.ROOT / "build/stai" / n, "stai.elf", f"NET={n}", f"NETU={n.upper()}")
                if a.build_only: continue
                x = struct.unpack("<10I", b.wait(elf, "Q", 0xCA1F0416, 60)); r[n] = dict(fault=x[2], bad=x[3], cyc=x[5:]); print(" ", r[n])
            if r: save("stai", r)
if __name__ == "__main__": main()
