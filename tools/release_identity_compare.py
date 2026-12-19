#!/usr/bin/env python3
"""Compare two release_identity_dump.sh trees (normalized disassembly).

usage: release_identity_compare.py BASE NEW [--nondet FILE.em ...]
Exit 1 on any differ or rc-mismatch.
"""
import filecmp, os, re, subprocess, sys

NONDET = set()

def read_arch(d):
    try:
        return open(os.path.join(d, "arch")).read().strip()
    except OSError:
        return "x64"

def objdump(path, arch):
    if arch == "x64":
        cmd = ["objdump", "-D", "-b", "binary", "-m", "i386:x86-64", "-M", "intel", "-w", path]
    else:
        cmd = ["aarch64-linux-gnu-objdump", "-D", "-b", "binary", "-m", "aarch64", "-w", path]
    out = subprocess.run(cmd, capture_output=True, text=True).stdout
    rows = []
    for ln in out.splitlines():
        parts = ln.split("\t")
        if len(parts) < 2 or not re.match(r"^\s*[0-9a-f]+:$", parts[0]):
            continue
        off = int(parts[0].strip()[:-1], 16)
        raw = parts[1].strip()
        text = re.sub(r"\s+", " ", " ".join(parts[2:]).strip())
        text = re.sub(r"\s*//.*$", "", text)
        if len(parts) == 2 and rows:        # continuation bytes of a long instruction
            rows[-1][1] += " " + raw
            continue
        rows.append([off, raw, text])
    return rows

def norm_x64(path):
    out = []
    for off, raw, text in objdump(path, "x64"):
        m = re.match(r"^movabs\s+(\w+),0x([0-9a-f]+)$", text)
        if m and int(m.group(2), 16) > 0xFFFFFFFF:
            out.append("%x movabs %s,PTR" % (off, m.group(1)))
        else:
            out.append("%x %s %s" % (off, raw, text))
    return out

BR = re.compile(r"^(b|bl|b\.\w+|cbz|cbnz|tbz|tbnz|adr|adrp|ldr|ldrsw|prfm)\s+(.*)$")

def norm_a64(path):
    rows = objdump(path, "arm64")
    # literal pool start = lowest target of a literal ldr
    pool = None
    for off, raw, text in rows:
        m = re.match(r"^ldr\s+[xwsdq]\d+, 0x([0-9a-f]+)$", text)
        if m:
            t = int(m.group(1), 16)
            pool = t if pool is None else min(pool, t)
    body = [r for r in rows if pool is None or r[0] < pool]
    poolw = [r[1] for r in rows if pool is not None and r[0] >= pool]
    # collapse mov/movk runs
    items = []  # (orig_off, text)
    i = 0
    while i < len(body):
        off, raw, text = body[i]
        m = re.match(r"^mov\s+(x\d+), #(-?(?:0x[0-9a-f]+|\d+))$", text)
        if m:
            reg = m.group(1)
            v = int(m.group(2), 0) & 0xFFFFFFFFFFFFFFFF
            j = i + 1
            while j < len(body):
                mk = re.match(r"^movk\s+%s, #(0x[0-9a-f]+|\d+)(?:, lsl #(\d+))?$" % reg, body[j][2])
                if not mk:
                    break
                imm = int(mk.group(1), 0)
                sh = int(mk.group(2) or 0)
                v = (v & ~(0xFFFF << sh)) | (imm << sh)
                j += 1
            items.append((off, "PTR %s" % reg if v > 0xFFFFFFFF else "MOVI %s,#%d" % (reg, v)))
            # a collapsed run spans several original offsets
            for k in range(i + 1, j):
                items.append((body[k][0], None))
            i = j
            continue
        items.append((off, text))
        i += 1
    live = [(o, t) for o, t in items if t is not None]
    # offsets of collapsed instrs still map to the run's index
    idx = {}
    n = 0
    for o, t in items:
        idx[o] = n if t is not None else n - 1
        if t is not None:
            n += 1
    out = []
    for o, t in live:
        m = BR.match(t)
        if m:
            mm = re.match(r"^(.*?)(?:^|, |\s)0x([0-9a-f]+)$", m.group(2))
            tm = re.search(r"0x([0-9a-f]+)\s*(<.*>)?$", t)
            if tm and (m.group(1) != "ldr" or re.match(r"^ldr\s+\w+, 0x", t)) and not re.search(r"\[", t):
                tgt = int(tm.group(1), 16)
                if pool is not None and tgt >= pool:
                    lab = "POOL+%d" % ((tgt - pool) // 4)
                else:
                    lab = "L%d" % idx.get(tgt, -1)
                t = t[:tm.start()] + lab
        out.append(t)
    words = []
    for w in poolw:
        for tok in w.split():       # objdump prints little-endian instruction words as hex bytes
            words.append(tok)
    # raw bytes -> 64-bit little-endian literals; pointers (> 32 bits) are masked
    bs = b''.join(int(t, 16).to_bytes(len(t) // 2, 'little') for t in words)
    lits = []
    for k in range(0, len(bs) - 7, 8):
        v = int.from_bytes(bs[k:k + 8], "little")
        lits.append("PTR" if v > 0xFFFFFFFF else "V%d" % v)
    if len(bs) % 8:
        lits.append("TAIL " + bs[len(bs) - len(bs) % 8:].hex())
    out.append("POOL %s" % " ".join(lits))
    return out

def list_fixtures(d):
    s = set()
    if os.path.isdir(d):
        for e in os.listdir(d):
            if e.endswith(".rc"):
                s.add(e[:-3])
    return s

def bins(d):
    if not os.path.isdir(d):
        return set()
    return {e for e in os.listdir(d) if e.endswith(".bin")}

def diff_ctx(a, b, n=3):
    for i in range(max(len(a), len(b))):
        x = a[i] if i < len(a) else "<end>"
        y = b[i] if i < len(b) else "<end>"
        if x != y:
            lo = max(0, i - n)
            res = []
            for k in range(lo, min(max(len(a), len(b)), i + n + 1)):
                res.append("   %s%-50s | %s" % ("*" if k == i else " ",
                           a[k] if k < len(a) else "<end>", b[k] if k < len(b) else "<end>"))
            return "\n".join(res)
    return ""

def read_rc(p):
    try:
        return open(p).read().strip()
    except OSError:
        return "?"

def compare_code(sub, base, new, arch, shown):
    bd, nd = os.path.join(base, sub), os.path.join(new, sub)
    fb, fn = list_fixtures(bd), list_fixtures(nd)
    st = dict(compared=0, identical=0, differ=0, only_base=len(fb - fn), only_new=len(fn - fb), rc=0)
    for fx in sorted(fb & fn):
        if read_rc(bd + "/%s.rc" % fx) != read_rc(nd + "/%s.rc" % fx):
            st["rc"] += 1
            print("  rc-mismatch %s/%s: %s vs %s" % (sub, fx, read_rc(bd + "/%s.rc" % fx), read_rc(nd + "/%s.rc" % fx)))
            continue
        bb, nb = bins(os.path.join(bd, fx)), bins(os.path.join(nd, fx))
        if bb != nb:
            st["differ"] += 1
            print("  bin-set differs %s/%s" % (sub, fx))
            continue
        for b in sorted(bb):
            st["compared"] += 1
            f = norm_x64 if arch == "x64" else norm_a64
            na, nb2 = f(os.path.join(bd, fx, b)), f(os.path.join(nd, fx, b))
            if na == nb2:
                st["identical"] += 1
            else:
                st["differ"] += 1
                if shown[0] < 6:
                    shown[0] += 1
                    print("  DIFF %s/%s/%s" % (sub, fx, b))
                    print(diff_ctx(na, nb2))
    return st

def compare_em(base, new):
    st = dict(compared=0, identical=0, differ=0, only_base=0, only_new=0, rc=0)
    for cfg in ("none", "full"):
        bd, nd = os.path.join(base, "em", cfg), os.path.join(new, "em", cfg)
        fb = {e for e in os.listdir(bd)} if os.path.isdir(bd) else set()
        fn = {e for e in os.listdir(nd)} if os.path.isdir(nd) else set()
        st["only_base"] += len(fb - fn); st["only_new"] += len(fn - fb)
        for e in sorted(fb & fn):
            st["compared"] += 1
            if filecmp.cmp(os.path.join(bd, e), os.path.join(nd, e), shallow=False):
                st["identical"] += 1
            else:
                if e in NONDET:
                    print("  EM differs but listed as nondeterministic (noise control): %s/%s" % (cfg, e))
                    st["identical"] += 1
                    continue
                st["differ"] += 1
                print("  EM differs %s/%s" % (cfg, e))
    return st

def main():
    args = sys.argv[1:]
    nondet = set()
    while "--nondet" in args:
        i = args.index("--nondet"); nondet.add(args[i + 1]); del args[i:i + 2]
    if len(args) != 2:
        print(__doc__); return 2
    base, new = args
    NONDET.update(nondet)
    arch = read_arch(base)
    shown = [0]
    bad = False
    subs = [("cli/none", arch), ("cli/full", arch), ("tw", "x64"), ("a64/none", "arm64"), ("a64/full", "arm64")]
    for sub, a in subs:
        if not os.path.isdir(os.path.join(base, sub)) and not os.path.isdir(os.path.join(new, sub)):
            continue
        st = compare_code(sub, base, new, a, shown)
        print("%-10s compared=%d identical=%d differ=%d only-in-base=%d only-in-new=%d rc-mismatch=%d" % (
            sub, st["compared"], st["identical"], st["differ"], st["only_base"], st["only_new"], st["rc"]))
        bad |= bool(st["differ"] or st["rc"] or st["only_base"] or st["only_new"])
    st = compare_em(base, new)
    print("%-10s compared=%d identical=%d differ=%d only-in-base=%d only-in-new=%d rc-mismatch=%d" % (
        "em", st["compared"], st["identical"], st["differ"], st["only_base"], st["only_new"], st["rc"]))
    bad |= bool(st["differ"] or st["only_base"] or st["only_new"])
    return 1 if bad else 0

if __name__ == "__main__":
    sys.exit(main())
