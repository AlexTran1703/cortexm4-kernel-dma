"""Board access through STM32CubeProgrammer: flash an ELF and read a symbol from SRAM while the firmware runs.
CUBE_CLI   path of STM32_Programmer_CLI (default: found on PATH)
STLINK_SN  ST-LINK serial number; required when several probes are attached, so that no other board is flashed
CROSS      toolchain prefix (default: arm-none-eabi-)"""
import os, pathlib, re, struct, subprocess, sys, time
ROOT = pathlib.Path(__file__).resolve().parent.parent
CLI, CROSS, SN = os.environ.get("CUBE_CLI", "STM32_Programmer_CLI"), os.environ.get("CROSS", "arm-none-eabi-"), os.environ.get("STLINK_SN")

def _exec(*a):
    try: return subprocess.run([str(x) for x in a], capture_output=True, text=True, errors="replace", timeout=60)
    except FileNotFoundError: sys.exit(f"{a[0]} not found: set CUBE_CLI / CROSS, see README.md")

def cli(*a, mode="HOTPLUG"):
    global SN
    if not SN:
        found = re.findall(r"ST-LINK SN\s*:\s*(\w+)", _exec(CLI, "-l", "stlink").stdout)
        if len(found) != 1: sys.exit(f"{len(found)} ST-LINK probes found {found}: attach the board, or choose one with STLINK_SN")
        SN = found[0]
    r = _exec(CLI, "-c", "port=SWD", f"sn={SN}", f"mode={mode}", *a)
    if r.returncode: sys.exit(r.stdout[-1500:])

def symbol(elf, name):
    for l in _exec(CROSS + "nm", "-S", elf).stdout.splitlines():
        f = l.split()
        if len(f) == 4 and f[-1] == name: return int(f[0], 16), int(f[1], 16)
    sys.exit(f"no symbol {name} in {elf}")

def flash(elf): cli("-w", elf, "-v", "-rst", mode="UR")

def read(addr, size, tmp):
    f = pathlib.Path(tmp) / "sram.bin"; f.unlink(missing_ok=True); cli("-r", hex(addr), hex(size), f); return f.read_bytes()

def wait(elf, name, magic, limit=100):
    """Flash, wait until {magic, done} appears at symbol name, return the whole symbol."""
    a, n = symbol(elf, name); flash(elf); t0 = time.time()
    while time.time() - t0 < limit:
        time.sleep(1); d = read(a, n, pathlib.Path(elf).parent); m, done = struct.unpack_from("<2I", d)
        if m == magic and done: return d
    sys.exit(f"timeout: magic {m:x}, done {done}")
