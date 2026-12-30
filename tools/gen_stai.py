"""The test networks (same shapes, strides, padding, random INT8 weights) as QDQ ONNX -> ST Edge AI C code. Run with a Python that has onnx.
STEDGEAI=/path/to/STEdgeAI/3.0 python tools/gen_stai.py OUT NAME     (cnn, ch12 or image2d; the C files go to OUT)"""
import math, os, pathlib, re, subprocess, sys
import numpy as np, onnx
from onnx import TensorProto as TP, helper as H, numpy_helper as N
ST = os.environ.get("STEDGEAI_CLI") or os.path.join(os.environ.get("STEDGEAI", ""), "Utilities/windows/stedgeai.exe")   # on Linux set STEDGEAI_CLI
out = pathlib.Path(sys.argv[1]).resolve(); out.mkdir(parents=True, exist_ok=True)
C = lambda o, k, s=1, d=1: ("conv", o, k, s, d)
P = ("max", 2); A = ("avg", 2); G = ("gap",); F = lambda o: ("fc", o)
S1 = [C(32,7,2), P, C(32,5), P, C(64,3), G, F(6)]
NETS = {"ch12": (1, 256, 12, S1), "cnn": (1, 128, 9, [C(32,5), P, C(64,5), P, C(64,3), G, F(6)]),
  "image2d": (32, 32, 3, [C(16,3), ("save",), C(16,3), C(16,3), ("add",), ("save",), C(32,3,2), C(32,3), ("addc",32),
                          ("save",), C(64,3,2), C(64,3), ("addc",64), G, F(10)])}
def build(name):
    h, w, c, L = NETS[name]; r = np.random.default_rng(1); nodes = []; ini = []; n = [0]
    def k(a, t=None): n[0] += 1; s = f"c{n[0]}"; ini.append(N.from_array(np.asarray(a, t), s)); return s
    def op(t, i, **kw): n[0] += 1; o = f"t{n[0]}"; nodes.append(H.make_node(t, i, [o], name=o, **kw)); return o
    def qdq(x): s, z = k(np.float32(.05)), k(np.int8(0)); return op("DequantizeLinear", [op("QuantizeLinear", [x, s, z]), s, z])
    def wt(sh, ax=0):
        q = r.integers(-127, 128, sh, dtype=np.int8); fan = q.size // sh[0]; sw = 1 / (math.sqrt(fan) * 73.0); m = sh[0]
        W = op("DequantizeLinear", [k(q), k(np.full(m, sw, np.float32)), k(np.zeros(m, np.int8))], axis=0)
        return W, op("DequantizeLinear", [k(np.full(m, 64, np.int32)), k(np.full(m, sw * .05, np.float32)), k(np.zeros(m, np.int32))], axis=0)
    def conv(x, h, w, c, o, kk, s=1, d=1):
        kh = kk if h > 1 else 1; W, b = wt((o, c, kh, kk)); pd = []
        for L_, K in ((h, kh), (w, kk)): lo = -(-L_ // s); t = max(0, (lo - 1) * s + (K - 1) * d + 1 - L_); pd.append((t // 2, t - t // 2))
        return qdq(op("Conv", [x, W, b], kernel_shape=[kh, kk], strides=[s if h > 1 else 1, s], dilations=[1, d], pads=[pd[0][0], pd[1][0], pd[0][1], pd[1][1]])), -(-h // s) if h > 1 else 1, -(-w // s), o
    x = qdq("input"); sv = None; flat = False
    for l in L:
        if l[0] == "conv": x, h, w, c = conv(x, h, w, c, *l[1:])
        elif l[0] in ("max", "avg"): x = op("MaxPool" if l[0] == "max" else "AveragePool", [x], kernel_shape=[1, 2], strides=[1, 2]); x = qdq(x); w //= 2
        elif l[0] == "save": sv = (x, h, w, c)
        elif l[0] == "add": x = qdq(op("Add", [x, sv[0]]))
        elif l[0] == "addc": W, b = wt((l[1], sv[3], 1, 1)); y = qdq(op("Conv", [sv[0], W, b], kernel_shape=[1, 1], strides=[2, 2])); x = qdq(op("Add", [x, y]))
        elif l[0] == "gap": x = qdq(op("GlobalAveragePool", [x])); h = w = 1
        elif l[0] == "fc" and (w > 1 or flat == "conv"):   # same MACs as a dense layer; ST keeps Flatten + Gemm in float here
            W, b = wt((l[1], c, 1, w)); x = qdq(op("Conv", [x, W, b], kernel_shape=[1, w])); w, c, flat = 1, l[1], "conv"
        elif l[0] == "fc":
            if not flat: x = op("Flatten", [x], axis=1); c = h * w * c; flat = True
            W, b = wt((l[1], c)); x = qdq(op("Gemm", [x, W, b], transB=1)); c = l[1]
    H0, W0, C0, _ = NETS[name]
    g = H.make_graph(nodes, name, [H.make_tensor_value_info("input", TP.FLOAT, [1, C0, H0, W0])], [H.make_tensor_value_info(x, TP.FLOAT, None)], ini)
    m = H.make_model(g, opset_imports=[H.make_opsetid("", 13)]); m.ir_version = 8; m = onnx.shape_inference.infer_shapes(m); onnx.checker.check_model(m); p = out / f"{name}.onnx"; onnx.save(m, p); return p
def gen(name):
    p = build(name); d = out
    q = subprocess.run([ST, "generate", "-m", str(p), "--target", "stm32f4", "--name", name, "-o", str(d), "-w", str(d / "ws"), "--c-api", "st-ai", "--optimization", "time", "--input-data-type", "int8", "--output-data-type", "int8"], capture_output=True, text=True, errors="replace")
    t = q.stdout + q.stderr; (out / f"{name}.log").write_text(t, encoding="utf8")
    return name, q.returncode, [l.strip() for l in t.splitlines() if re.search(r"^\s*(macc|weights \(ro\)|activations \(rw\)|ram \(total\))|error|E\d{3}", l, re.I)][:6]
r = gen(sys.argv[2]); print(*r); sys.exit(r[1])
