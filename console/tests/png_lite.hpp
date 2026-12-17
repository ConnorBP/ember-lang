// png_lite: a small test-only PNG reader (no zlib: find_package(ZLIB) fails in the aarch64 cross build). zlib inflate (stored,
// fixed and dynamic Huffman blocks; the Adler-32 is checked) and PNG decoding: IHDR / IDAT / IEND, 8-bit, non-interlaced,
// colour types 2 (RGB) and 6 (RGBA), filters 0..4. The result is always RGBA (alpha 255 for type 2). Chunk CRCs are not checked
// (the committed files are pinned by the FNV in cases.json). Not for production use.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace png_lite {

namespace detail {

struct Bits {
  const uint8_t* p;
  size_t n, pos = 0;
  uint32_t buf = 0;
  int cnt = 0;
  bool err = false;
  Bits(const uint8_t* d, size_t len) : p(d), n(len) {}
  uint32_t get(int k) {
    while (cnt < k) {
      if (pos >= n) { err = true; return 0; }
      buf |= uint32_t(p[pos++]) << cnt;
      cnt += 8;
    }
    uint32_t v = buf & ((1u << k) - 1u);
    buf >>= k;
    cnt -= k;
    return v;
  }
  void align() { buf = 0; cnt = 0; }
};

struct Huff {  // canonical Huffman decoding tables (counts per length, symbols sorted by code)
  uint16_t count[16] = {};
  uint16_t sym[288] = {};
  bool build(const uint8_t* len, int n) {
    std::memset(count, 0, sizeof count);
    for (int i = 0; i < n; ++i) ++count[len[i]];
    count[0] = 0;
    int left = 1;
    for (int l = 1; l < 16; ++l) {
      left <<= 1;
      left -= count[l];
      if (left < 0) return false;  // over-subscribed
    }
    uint16_t offs[16] = {};
    for (int l = 1; l < 15; ++l) offs[l + 1] = uint16_t(offs[l] + count[l]);
    for (int i = 0; i < n; ++i) if (len[i]) sym[offs[len[i]]++] = uint16_t(i);
    return true;
  }
  int decode(Bits& b) const {
    int code = 0, first = 0, index = 0;
    for (int l = 1; l < 16; ++l) {
      code |= int(b.get(1));
      if (b.err) return -1;
      int c = count[l];
      if (code - c < first) return sym[index + (code - first)];
      index += c;
      first += c;
      first <<= 1;
      code <<= 1;
    }
    return -1;
  }
};

inline uint32_t adler32(const uint8_t* p, size_t n) {
  uint32_t a = 1, b = 0;
  for (size_t i = 0; i < n; ++i) {
    a = (a + p[i]) % 65521u;
    b = (b + a) % 65521u;
  }
  return (b << 16) | a;
}

}  // namespace detail

// zlib stream -> bytes. False (err set) on any malformed input or an Adler-32 mismatch.
inline bool inflate_zlib(const uint8_t* in, size_t n, std::vector<uint8_t>& out, std::string& err) {
  using namespace detail;
  out.clear();
  if (n < 6) { err = "zlib: truncated"; return false; }
  if ((in[0] & 15) != 8 || ((in[0] << 8) | in[1]) % 31 != 0 || (in[1] & 0x20)) { err = "zlib: bad header"; return false; }
  Bits b(in + 2, n - 2 - 4);
  static const uint16_t lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
  static const uint8_t lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
  static const uint16_t dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
  static const uint8_t dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
  bool last = false;
  while (!last) {
    last = b.get(1) != 0;
    const uint32_t type = b.get(2);
    if (b.err) { err = "zlib: truncated block header"; return false; }
    if (type == 0) {
      b.align();
      if (b.pos + 4 > b.n) { err = "zlib: truncated stored block"; return false; }
      const uint32_t len = b.p[b.pos] | (uint32_t(b.p[b.pos + 1]) << 8), nlen = b.p[b.pos + 2] | (uint32_t(b.p[b.pos + 3]) << 8);
      b.pos += 4;
      if ((len ^ 0xFFFFu) != nlen || b.pos + len > b.n) { err = "zlib: bad stored block"; return false; }
      out.insert(out.end(), b.p + b.pos, b.p + b.pos + len);
      b.pos += len;
      continue;
    }
    if (type == 3) { err = "zlib: bad block type"; return false; }
    Huff lit, dist;
    if (type == 1) {
      uint8_t l[288];
      for (int i = 0; i < 144; ++i) l[i] = 8;
      for (int i = 144; i < 256; ++i) l[i] = 9;
      for (int i = 256; i < 280; ++i) l[i] = 7;
      for (int i = 280; i < 288; ++i) l[i] = 8;
      lit.build(l, 288);
      uint8_t d[30];
      for (int i = 0; i < 30; ++i) d[i] = 5;
      dist.build(d, 30);
    } else {
      const int nlen = int(b.get(5)) + 257, ndist = int(b.get(5)) + 1, ncode = int(b.get(4)) + 4;
      if (b.err || nlen > 286 || ndist > 30) { err = "zlib: bad dynamic header"; return false; }
      static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
      uint8_t cl[19] = {};
      for (int i = 0; i < ncode; ++i) cl[order[i]] = uint8_t(b.get(3));
      Huff clh;
      if (!clh.build(cl, 19)) { err = "zlib: bad code-length code"; return false; }
      uint8_t lens[320] = {};
      int i = 0;
      while (i < nlen + ndist) {
        int s = clh.decode(b);
        if (s < 0) { err = "zlib: bad code-length symbol"; return false; }
        if (s < 16) { lens[i++] = uint8_t(s); continue; }
        int rep, val = 0;
        if (s == 16) {
          if (i == 0) { err = "zlib: repeat with no previous length"; return false; }
          val = lens[i - 1];
          rep = 3 + int(b.get(2));
        } else if (s == 17) rep = 3 + int(b.get(3));
        else rep = 11 + int(b.get(7));
        if (b.err || i + rep > nlen + ndist) { err = "zlib: bad repeat"; return false; }
        while (rep--) lens[i++] = uint8_t(val);
      }
      if (!lit.build(lens, nlen) || !dist.build(lens + nlen, ndist)) { err = "zlib: bad Huffman table"; return false; }
    }
    for (;;) {
      int s = lit.decode(b);
      if (s < 0 || b.err) { err = "zlib: bad literal/length symbol"; return false; }
      if (s < 256) { out.push_back(uint8_t(s)); continue; }
      if (s == 256) break;
      s -= 257;
      if (s >= 29) { err = "zlib: bad length symbol"; return false; }
      const int len = lbase[s] + int(b.get(lext[s]));
      const int ds = dist.decode(b);
      if (ds < 0 || ds >= 30 || b.err) { err = "zlib: bad distance symbol"; return false; }
      const size_t d = dbase[ds] + b.get(dext[ds]);
      if (b.err || d > out.size()) { err = "zlib: distance too far back"; return false; }
      size_t from = out.size() - d;
      for (int k = 0; k < len; ++k) out.push_back(out[from + size_t(k)]);
    }
  }
  const uint8_t* t = in + n - 4;
  const uint32_t want = (uint32_t(t[0]) << 24) | (uint32_t(t[1]) << 16) | (uint32_t(t[2]) << 8) | t[3];
  if (adler32(out.data(), out.size()) != want) { err = "zlib: Adler-32 mismatch"; return false; }
  return true;
}

struct Image {
  int w = 0, h = 0;
  std::vector<uint8_t> rgba;  // w * h * 4, row 0 = top
};

inline bool decode(const uint8_t* d, size_t n, Image& img, std::string& err) {
  static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
  if (n < 8 || std::memcmp(d, sig, 8) != 0) { err = "png: bad signature"; return false; }
  size_t pos = 8;
  uint32_t W = 0, H = 0;
  int ctype = -1;
  bool have_ihdr = false, end = false;
  std::vector<uint8_t> idat;
  while (pos + 12 <= n && !end) {
    const uint32_t len = (uint32_t(d[pos]) << 24) | (uint32_t(d[pos + 1]) << 16) | (uint32_t(d[pos + 2]) << 8) | d[pos + 3];
    const char* type = reinterpret_cast<const char*>(d + pos + 4);
    if (size_t(len) + 12 > n - pos) { err = "png: truncated chunk"; return false; }
    const uint8_t* body = d + pos + 8;
    if (!std::memcmp(type, "IHDR", 4)) {
      if (len != 13) { err = "png: bad IHDR"; return false; }
      W = (uint32_t(body[0]) << 24) | (uint32_t(body[1]) << 16) | (uint32_t(body[2]) << 8) | body[3];
      H = (uint32_t(body[4]) << 24) | (uint32_t(body[5]) << 16) | (uint32_t(body[6]) << 8) | body[7];
      ctype = body[9];
      if (body[8] != 8 || (ctype != 2 && ctype != 6) || body[10] != 0 || body[11] != 0 || body[12] != 0) {
        err = "png: unsupported (need 8-bit RGB/RGBA, non-interlaced)";
        return false;
      }
      if (!W || !H || W > 16384 || H > 16384) { err = "png: bad size"; return false; }
      have_ihdr = true;
    } else if (!std::memcmp(type, "IDAT", 4)) {
      idat.insert(idat.end(), body, body + len);
    } else if (!std::memcmp(type, "IEND", 4)) {
      end = true;
    }
    pos += size_t(len) + 12;
  }
  if (!have_ihdr || !end) { err = "png: missing IHDR/IEND"; return false; }
  std::vector<uint8_t> raw;
  if (!inflate_zlib(idat.data(), idat.size(), raw, err)) return false;
  const int bpp = ctype == 6 ? 4 : 3;
  const size_t stride = size_t(W) * size_t(bpp);
  if (raw.size() != (stride + 1) * H) { err = "png: decoded size mismatch"; return false; }
  std::vector<uint8_t> px(stride * H);
  for (uint32_t y = 0; y < H; ++y) {
    const uint8_t f = raw[y * (stride + 1)];
    const uint8_t* src = &raw[y * (stride + 1) + 1];
    uint8_t* cur = &px[y * stride];
    const uint8_t* up = y ? &px[(y - 1) * stride] : nullptr;
    for (size_t i = 0; i < stride; ++i) {
      const int a = i >= size_t(bpp) ? cur[i - bpp] : 0, b = up ? up[i] : 0, c = (up && i >= size_t(bpp)) ? up[i - bpp] : 0;
      int add = 0;
      switch (f) {
        case 0: add = 0; break;
        case 1: add = a; break;
        case 2: add = b; break;
        case 3: add = (a + b) / 2; break;
        case 4: {
          const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
          add = (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
          break;
        }
        default: err = "png: bad filter"; return false;
      }
      cur[i] = uint8_t(src[i] + add);
    }
  }
  img.w = int(W);
  img.h = int(H);
  img.rgba.assign(size_t(W) * H * 4, 255);
  for (size_t i = 0; i < size_t(W) * H; ++i) std::memcpy(&img.rgba[i * 4], &px[i * size_t(bpp)], size_t(bpp));
  return true;
}

}  // namespace png_lite
