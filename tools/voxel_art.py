#!/usr/bin/env python3
"""Writes console/examples/voxel/art.ember from Cairnlight's looks.ember: its 8x8 block textures and its block table, as one u8 array a shader reads.
Usage: voxel_art.py <cairnlight looks.ember> <out art.ember>.  Layout of `art`: texture t at t*64 (row by row, a palette index each;
'.' (a hole in a leaf) is 1), then at 1024 + id*4: side texture, top texture, flags (1 liquid, 4 holes), light given off (0..15);
then at 2048 + t the texture's most common colour (what far blocks show)."""
import re, sys
src = open(sys.argv[1]).read()
T = {m.group(1): int(m.group(2)) for m in re.finditer(r'const (T_\w+): i64 = (\d+);', src)}
B = {m.group(1): int(m.group(2)) for m in re.finditer(r'const (B_\w+): i64 = (\d+);', src)}
art = [0] * 4096
tex_used = set()
for m in re.finditer(r'vox_tex\(r"""(.*?)""", (T_\w+)\);', src, re.S):
    rows = [r.strip() for r in m.group(1).strip().splitlines()]
    t = T[m.group(2)]
    tex_used.add(t)
    assert len(rows) == 8 and all(len(r) == 8 for r in rows), (m.group(2), rows)
    for y, r in enumerate(rows):
        for x, c in enumerate(r):
            art[t * 64 + y * 8 + x] = 1 if c == '.' else int(c, 16)
for t in tex_used:
    cnt = {}
    for i in range(64):
        c = art[t * 64 + i]
        cnt[c] = cnt.get(c, 0) + 1
    art[2048 + t] = sorted(cnt.items(), key=lambda kv: (-kv[1], kv[0]))[0][0]
blocks = {}
for m in re.finditer(r'vox_block\((B_\w+), (T_\w+), (T_\w+), ([^;]+)\);', src):
    flags = eval(m.group(4).split('//')[0].strip())
    bid = B[m.group(1)]
    blocks[bid] = (T[m.group(2)], T[m.group(3)], flags & 15, (flags >> 4) & 15)
    art[1024 + bid * 4:1024 + bid * 4 + 4] = list(blocks[bid])
out = ["// VOXEL - the block art, made by tools/voxel_art.py from Cairnlight's looks.ember (do not edit by hand).",
       "// art[t * 64 + y * 8 + x] is the palette colour of texel (x, y) of texture t; art[1024 + id * 4 ..] is a block's side texture, top texture, flags (1 liquid, 4 holes)",
       "// and the light it gives off; art[2048 + t] is a texture's commonest colour, which far blocks show.", ""]
for k, v in sorted(B.items(), key=lambda kv: kv[1]):
    if v in blocks: out.append("const %s: i64 = %d;" % (k, v))
out.append("")
out.append("global art: u8[4096] = [")
for i in range(0, 4096, 32):
    out.append("    " + ", ".join(str(v) for v in art[i:i + 32]) + ",")
out[-1] = out[-1].rstrip(',')
out.append("];")
open(sys.argv[2], 'w').write("\n".join(out) + "\n")
print("textures", sorted(tex_used), "blocks", blocks)
