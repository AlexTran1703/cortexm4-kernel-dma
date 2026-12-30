"""Recompute the numbers of the paper from results/ (or from another folder): python tools/report.py [FOLDER]
Checks first that every kernel and DMA setting gave the same outputs, moved its data intact and at the intended rate."""
import json, pathlib, sys
DIR = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else pathlib.Path(__file__).resolve().parent.parent / "results")
load = lambda n: json.load(open(DIR / f"{n}.json")); nets = lambda n: load(n)["nets"]
pct = lambda a, b: 100 * (a / b - 1)
def rng(v, d=1): v = list(v); return f"{min(v):.{d}f}..{max(v):.{d}f}"
K, STD, NAME = ("cmsis", "reuse", "packed"), ("cnn", "resnet", "tcn"), dict(cnn="CNN", resnet="ResNet1D", tcn="TCN", dscnn="DS-CNN")
SIX = [(n, w) for n in STD for w in (0, 1)]                                   # the six cases: weights in Flash (0) or SRAM (1)

# Row order in the result files; each entry is a pair (weights in Flash, weights in SRAM). See CFG in fw/main.c.
IDLE, SINGLE, BURST = 0, 4, 5                                                 # stress_*
SHAPES = "byte half word burst4 burst8 burst16 paced".split()                 # copy_*: 1 + 8 * rate + shape, rates 5, 10, 20 MB/s
copy = lambda rate, shape: 1 + 8 * (5, 10, 20).index(rate) + SHAPES.index(shape)
CAPTURE = {12.5: 1, 11.1: 10, 9.1: 13, 6.25: 16}; DISPLAY, BOTH = 4, 7       # stream_*: +0 item-wide, +1 packed to words, +2 packed bursts
P50, P99, MEAN_COPY, MAX_COPY, MISSED, FIFO_ERR, ROWS, DAMAGED = 0, 2, 4, 5, 6, 7, 8, 10     # ext[] of copy_*, stream_*, wear_*

stress = {k: nets(f"stress_{k}") for k in (*K, "packed_split")}
C, S, W = ({k: nets(f"{e}_{k}") for k in K} for e in ("copy", "stream", "wear"))
at = lambda D, k, n, j, w: D[k][n][2 * j + w]
slow = lambda D, k, n, j, w: pct(at(D, k, n, j, w)["mean"], at(D, k, n, 0, w)["mean"])

def check():
    for D in (stress, C, S, W):
        for k in D:
            for n, rows in D[k].items(): assert {r["hash"] for r in rows if r["mean"]} == {D["cmsis"][n][0]["hash"]}, ("outputs differ", k, n)
    for D in (C, S, W):
        assert not any(r["ext"][DAMAGED] for k in K for rows in D[k].values() for r in rows), "copied data damaged"
    for k in K:
        for n in (*STD, "dscnn"):
            for r in S[k][n][2:8]: assert abs(r["ext"][ROWS] * 4096 / r["dma_cyc"] * 100 / 12.5 - 1) < .02, ("capture rate", k, n)
    print("checks passed: identical outputs, intact copies, intended capture rate")

def kernels():
    print("\nTable 2. Latency (ms): no DMA | 32-bit single stress | burst x4 stress, CMSIS-NN then packed-load")
    for n in (*STD, "dscnn"):
        for w in (0, 1): print(f"  {NAME[n]:9}{('Flash', 'SRAM')[w]:6}", " | ".join(" ".join(f"{at(stress, k, n, j, w)['mean'] / 1e5:5.1f}" for k in ("cmsis", "packed")) for j in (IDLE, SINGLE, BURST)))
    for ref in ("cmsis", "reuse"):
        print(f"  packed-load against {ref}, latency reduction %:", *(f"{t} {rng(-pct(at(stress, 'packed', n, j, w)['mean'], at(stress, ref, n, j, w)['mean']) for n, w in SIX)};" for t, j in (("no DMA", IDLE), ("single", SINGLE), ("burst", BURST))))
    print("\nTable 3. Slowdown (%) of the CNN: CMSIS-NN, split LDR, grouped LDM")
    for w in (0, 1):
        for t, j in (("single", SINGLE), ("burst x4", BURST)): print(f"  {('Flash', 'SRAM')[w]:6}{t:9}", *(f"{slow(stress, k, 'cnn', j, w):5.1f}" for k in ("cmsis", "packed_split", "packed")))
    print("  split against grouped, latency %:", *(f"{t} {rng(pct(at(stress, 'packed_split', n, j, w)['mean'], at(stress, 'packed', n, j, w)['mean']) for n, w in SIX)};" for t, j in (("no DMA", IDLE), ("single", SINGLE), ("burst", BURST))))
    rate = lambda r: r["items"] / r["dma_cyc"]
    print("  DMA rate beside packed-load against CMSIS-NN %:", rng(pct(rate(at(stress, "packed", n, j, w)), rate(at(stress, "cmsis", n, j, w))) for n in (*STD, "dscnn") for j in (SINGLE, BURST) for w in (0, 1)))
    s = load("stai"); sc = {k: nets(f"scen_{k}") for k in K}; im = {k: nets(f"image2d_{k}") for k in ("cmsis", "packed")}
    print("\nST Edge AI 3.0 (no DMA | single stress): packed-load latency against it %, slowdown of each %")
    for n, D, j in (("cnn", stress, SINGLE), ("ch12", sc, 7)):
        a, b, c = at(D, "packed", n, 0, 0)["mean"], at(D, "packed", n, j, 0)["mean"], s[n]["cyc"]
        print(f"  {n:8}{pct(a, c[0]):5.1f} | {pct(b, c[1]):5.1f}   ST {pct(c[1], c[0]):.1f}, packed-load {pct(b, a):.1f}")
    print(f"  image2d ST against packed-load, no DMA: {pct(s['image2d']['cyc'][0], im['packed']['image2d'][0]['mean']):.1f}")
    p = load("probe")["cycles"]; print("  Fig. 1(d), cycles added to four words by a copy:", *(f"{t} {p[q][1] - p[q][0]:.1f};" for t, q in (("4 LDR", "SSSS..."), ("one LDM", "Ssss..."))))

def dma():
    print("\nFig. 2(a). CNN, weights in SRAM, copy at 10 MB/s, slowdown %:", *SHAPES[:6])
    for k in K: print(f"  {k:7}", *(f"{slow(C, k, 'cnn', copy(10, s), 1):6.1f}" for s in SHAPES[:6]))
    print("Fig. 2(b). Burst x4 minus 32-bit single, percentage points, at 5, 10, 20 MB/s")
    for k in K: print(f"  {k:7}", *(rng(slow(C, k, n, copy(r, "burst4"), w) - slow(C, k, n, copy(r, "word"), w) for n, w in SIX) for r in (5, 10, 20)))
    print("Fig. 2(c). CNN, weights in SRAM, capture at", *CAPTURE, "MB/s: 8-bit | packed to 32-bit; range of packed over the six cases")
    for k in K: print(f"  {k:7}", *(f"{slow(S, k, 'cnn', j, 1):5.1f}" for j in CAPTURE.values()), "|", *(f"{slow(S, k, 'cnn', j + 1, 1):5.1f}" for j in CAPTURE.values()), "|", rng(slow(S, k, n, j + 1, w) for j in CAPTURE.values() for n, w in SIX))
    print("Slowdown with bursts x16 / with bursts x4, 10 MB/s:", rng(slow(C, k, n, copy(10, "burst16"), w) / slow(C, k, n, copy(10, "burst4"), w) for k in K for n, w in SIX))
    print("Not in the paper: DMA-added time removed by pacing 32-bit singles %:", *(f"{k} {rng(100 - 100 * slow(C, k, n, copy(r, 'paced'), w) / slow(C, k, n, copy(r, 'word'), w) for r in (5, 10, 20) for n, w in SIX)};" for k in K))
    print("Not in the paper: mean completion at 20 MB/s (us), packed-load:", *(f"{s} {rng(at(C, 'packed', n, copy(20, s), w)['ext'][MEAN_COPY] / 100 for n, w in SIX)};" for s in ("word", "paced")))
    print("Missed copies:", {(k, r, s): m for k in K for r in (5, 10, 20) for s in SHAPES if (m := sum(at(C, k, n, copy(r, s), w)["ext"][MISSED] for n, w in SIX))})
    F = {k: nets(f"fifofull_{k}") for k in ("cmsis", "packed")}; err = lambda D, j: sum(at(D, k, n, j, w)["ext"][FIFO_ERR] for k in ("cmsis", "packed") for n, w in SIX)
    print(f"FIFO errors, capture + display: words at half-full FIFO {err(S, BOTH + 1)}, words at full FIFO {err(F, BOTH + 1)}, bursts x4 {err(S, BOTH + 2)} and {err(F, BOTH + 2)} (same setting, two runs)")

def joint():
    print("\nTable 4. A CMSIS-NN usual DMA, B packed-load usual, C CMSIS-NN tuned, D packed-load tuned\n  slowdown % A, B, C, D | latency reduction against A %, B, C, D | DMA-added time removed by D %")
    tuned = dict(cmsis=copy(20, "burst4"), packed=copy(20, "word"))
    T = [("copy, 32-bit single", C, SIX, copy(20, "word"), tuned), ("copy, 8-bit single", C, SIX, copy(20, "byte"), tuned)]
    T += [(t, S, SIX, j, dict(cmsis=j + 1, packed=j + 1)) for t, j in (("capture", 1), ("display", DISPLAY), ("capture + display", BOTH))]
    T += [("wearable workload", W, [("ch12", 0), ("ch12", 1)], 1, dict(cmsis=3, packed=2))]
    for t, D, cases, usual, tune in T:
        X = [[(at(D, k, n, j, w)["mean"], at(D, k, n, 0, w)["mean"]) for k, j in (("cmsis", usual), ("packed", usual), ("cmsis", tune["cmsis"]), ("packed", tune["packed"]))] for n, w in cases]
        print(f"  {t:20}", *(rng(pct(*x[i]) for x in X) for i in range(4)), "|", *(rng(-pct(x[i][0], x[0][0]) for x in X) for i in (1, 2, 3)), "|", rng((100 - 100 * (x[3][0] - x[3][1]) / (x[0][0] - x[0][1]) for x in X), 0))

def wear():
    print("\nTable 5. Wearable workload, weights in SRAM: median ms, slowdown %, longest refill us, missed")
    for t, k, j in (("A", "cmsis", 1), ("B", "packed", 1), ("C", "cmsis", 3), ("D", "packed", 2)):
        e, z = at(W, k, "ch12", j, 1)["ext"], at(W, k, "ch12", 0, 1)["ext"][P50]; print(f"  {t} {e[P50] / 1e5:.2f} {pct(e[P50], z):.1f} {e[MAX_COPY] / 100:.0f} {e[MISSED]}")
    s = {k: nets(f"scen_{k}")["ch12"] for k in K}
    print("Sensors, + SD card (SDIO), + SD card (SPI), + radio, without display: median slowdown at most", f"{max(pct(s[k][2 * j + w]['ext'][0], s[k][w]['ext'][0]) for k in K for j in (1, 2, 3, 4) for w in (0, 1)):.2f} %")

if __name__ == "__main__": check(); kernels(); dma(); joint(); wear()
