// shader_text_test --repo ROOT: the last step of a shader's text (console/core/shader_text.cpp) leaves the program alone.
// 1. cases by hand: which brackets go and which stay, which functions, macros, globals and structs are left out
// 2. 20,000 random expressions: a parser of this file's own writes the tree of the text before and after with every bracket in it; the trees are equal.
//    Control: one more pair of brackets taken out of the short text is seen as another tree
// 3. every shader of the repository: the long text without the functions nobody calls and the short text have the same trees, with numbers compared as the f32 they are
// 4. 200,000 brackets in each other do not fall over
// Prints "shader_text_test: PASS" on success.
#include <dirent.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#include "ember_console.hpp"
#include "shader_text.hpp"

using namespace ember::console;

namespace {
int checks = 0, bad = 0;
void ok(bool c, const std::string& what) {
  ++checks;
  if (!c) { ++bad; std::fprintf(stderr, "FAIL %s\n", what.c_str()); }
}

// ---- the parser of this test: the text with a bracket round every operation --------------------------------------------------------------------------
struct Tree {
  std::vector<std::string> t;
  size_t i = 0;
  std::string out;

  explicit Tree(const std::string& g) {
    for (size_t k = 0; k < g.size();) {
      const char c = g[k];
      size_t e = k + 1;
      if (std::isspace((unsigned char)c)) { ++k; continue; }
      if (c == '/' && k + 1 < g.size() && g[k + 1] == '/') { while (k < g.size() && g[k] != '\n') ++k; continue; }
      if (c == '#') { while (e < g.size() && g[e] != '\n') ++e; }
      else if (std::isdigit((unsigned char)c) || (c == '.' && e < g.size() && std::isdigit((unsigned char)g[e]))) {
        const bool hex = c == '0' && e < g.size() && (g[e] == 'x' || g[e] == 'X');
        while (e < g.size() && (std::isalnum((unsigned char)g[e]) || g[e] == '.' || (!hex && (g[e] == '-' || g[e] == '+') && (g[e - 1] == 'e' || g[e - 1] == 'E')))) ++e;
        std::string n = g.substr(k, e - k);
        if (!hex && n.find_first_of(".eE") != std::string::npos) {   // a float: the bits of the f32
          const float f = std::strtof(n.c_str(), nullptr);
          uint32_t b; std::memcpy(&b, &f, 4);
          char s[32]; std::snprintf(s, sizeof s, "F%08x", b); n = s;
        }
        t.push_back(n); k = e; continue;
      } else if (std::isalpha((unsigned char)c) || c == '_') { while (e < g.size() && (std::isalnum((unsigned char)g[e]) || g[e] == '_')) ++e; }
      else {
        static const char* const ops = " <<= >>= << >> <= >= == != && || ^^ ++ -- += -= *= /= %= &= |= ^= ";
        for (size_t n = 3; n >= 2; --n) if (k + n <= g.size() && std::strstr(ops, (" " + g.substr(k, n) + " ").c_str())) { e = k + n; break; }
      }
      t.push_back(g.substr(k, e - k));
      k = e;
    }
  }
  bool at(const char* s) const { return i < t.size() && t[i] == s; }
  static bool name(const std::string& s) { return std::isalpha((unsigned char)s[0]) || s[0] == '_' || std::isdigit((unsigned char)s[0]); }
  static int level(const std::string& o) {   // the higher the tighter
    static const std::vector<std::vector<const char*>> L = {{"=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>="}, {"?"}, {"||"}, {"^^"}, {"&&"}, {"|"}, {"^"}, {"&"},
                                                            {"==", "!="}, {"<", ">", "<=", ">="}, {"<<", ">>"}, {"+", "-"}, {"*", "/", "%"}};
    for (size_t k = 0; k < L.size(); ++k) for (const char* x : L[k]) if (o == x) return int(k) + 1;
    return 0;
  }
  // what stands between two brackets, or the whole text: expressions, and the words and marks between them
  bool comma = false;   // of the last run: a comma stood in it, not deeper
  std::string run(const char* end) {
    std::string r;
    bool c = false;
    while (i < t.size() && !(end && at(end))) {
      const std::string& w = t[i];
      if (w[0] == '#' || w == ";" || w == "," || w == ":" || w == "{" || w == "}" || w == "return" || w == "else" || w == "case" || w == "default" || w == "const") { c |= w == ","; r += w + " "; ++i; continue; }
      r += expr(1) + " ";
    }
    if (end) { if (i >= t.size()) throw std::runtime_error("open bracket"); ++i; }
    comma = c;
    return r;
  }
  std::string unary() {
    if (i >= t.size()) throw std::runtime_error("an operand is missing");
    const std::string w = t[i];
    if (w == "-" || w == "+" || w == "!" || w == "~" || w == "++" || w == "--") { ++i; return "[" + w + unary() + "]"; }
    std::string r;
    if (w == "(") { ++i; r = run(")"); while (!r.empty() && r.back() == ' ') r.pop_back(); if (comma) r = "(" + r + ")"; }
    else if (name(w)) { r = w; ++i; }
    else throw std::runtime_error("not an operand: " + w);
    for (;;) {
      if (at(".")) { ++i; r += "." + t.at(i++); }
      else if (at("[")) { ++i; r = r + "<" + run("]") + ">"; }
      else if (at("(")) { ++i; r = r + "<<" + run(")") + ">>"; }
      else if (at("++") || at("--")) r = "[" + r + t[i++] + "]";
      else return r;
    }
  }
  std::string expr(int least) {
    std::string l = unary();
    while (i < t.size()) {
      const int lv = level(t[i]);
      if (lv == 0 || lv < least) return l;
      const std::string o = t[i++];
      if (o == "?") {
        const std::string a = expr(1);
        if (!at(":")) throw std::runtime_error("`:` is missing");
        ++i;
        const std::string b = expr(2);
        l = "[" + l + " ? " + a + " : " + b + "]";
      } else l = "[" + l + " " + o + " " + expr(lv == 1 ? 1 : lv + 1) + "]";
    }
    return l;
  }
};
std::string tree(const std::string& g) {
  Tree t(g);
  try { return t.run(nullptr); } catch (const std::exception& e) { return std::string("no tree: ") + e.what(); }
}

std::string tight(std::string g) { glsl_tighten(g); return g; }
std::string reached(std::string g) { glsl_drop_unreached(g); return g; }

void by_hand() {
  const struct { const char* in; const char* out; } k[] = {
      {"((a * b) + c)", "a*b+c"}, {"(a - b) - c", "a-b-c"}, {"a - (b - c)", "a-(b-c)"}, {"a + (b + c)", "a+(b+c)"}, {"(a + b) * c", "(a+b)*c"}, {"a * (b / c)", "a*(b/c)"}, {"(a * b) / c", "a*b/c"},
      {"a - (-b)", "a- -b"}, {"a * (-b)", "a*-b"}, {"-(-a)", "-(-a)"}, {"-(a * b)", "-(a*b)"}, {"!(a)", "!a"}, {"!(a && b)", "!(a&&b)"}, {"-(f(x))", "-f(x)"}, {"(-a).x", "(-a).x"}, {"(a + b).xy", "(a+b).xy"},
      {"(v).x", "v.x"}, {"(a)[(i + 1)]", "a[i+1]"}, {"f((a), ((b + c)))", "f(a,b+c)"}, {"f((a, b))", "f((a,b))"}, {"(a ? b : c) ? d : e", "(a?b:c)?d:e"}, {"a ? (b) : ((c ? d : e))", "a?b:c?d:e"},
      {"(a < b) ? (c + d) : e", "a<b?c+d:e"}, {"(a ? b : c) + d", "(a?b:c)+d"}, {"d + (a ? b : c)", "d+(a?b:c)"}, {"(a & 4) != 0", "(a&4)!=0"}, {"(a | b) & c", "(a|b)&c"}, {"(a & b) | (c & d)", "a&b|c&d"},
      {"(a << 3) + b", "(a<<3)+b"}, {"a << (b + c)", "a<<b+c"}, {"(a && b) || c", "a&&b||c"}, {"a && (b || c)", "a&&(b||c)"}, {"(a == b) && (!c)", "a==b&&!c"}, {"(a & b) & (c)", "a&b&c"}, {"a == (-1)", "a==-1"}, {"a + (+b)", "a+ +b"}, {"a - b", "a-b"}, {"(a++) + b", "a++ +b"},
      {"1.5 - (-2.25)", "1.5- -2.25"}, {"(3).x", "(3).x"}, {"1e-07 + (x)", "1e-07+x"}, {"0x1e + (x)", "0x1e+x"}};
  for (const auto& c : k) {
    const std::string t = tight(std::string("int main2() {\n  return (") + c.in + ");\n}\n");
    const std::string want = std::string(c.out[0] == '(' || c.out[0] == '-' || c.out[0] == '!' ? "int main2(){return" : "int main2(){return ") + c.out + ";}\n";
    auto plain = [](std::string s) { const size_t i = s.find("return "); return i == std::string::npos ? s : s.erase(i + 6, 1); };
    ok(plain(t) == plain(want), std::string("brackets: ") + c.in + " gives " + t);
  }
  ok(tight("void f(){for(int i=(0);(i<(n));i++){(a)=(b);a[(i)]+=(c);}if((a>b))return;else(x)=1;}\n") == "void f(){for(int i=0;i<n;i++){(a)=b;a[i]+=c;}if(a>b)return;else(x)=1;}\n", "brackets of statements: " +
     tight("void f(){for(int i=(0);(i<(n));i++){(a)=(b);a[(i)]+=(c);}if((a>b))return;else(x)=1;}\n"));
  const std::string keep = "uniform sampler2D u_fb, u_lp;\nvoid main() {\n  int v = ((1));\n}\n";
  ok(tight(keep) == keep, "main and the declarations of uniforms stay letter for letter (the hosts look for pieces of them)");

  const std::string g =
      "#version 300 es\nprecision highp float;\nuniform vec4 u_a;\nuniform vec4 u_none;\n#define TWICE(x) two((x), K)\n#define NEVER(x) gone(x)\nconst float K = 2.0;\nfloat unused = 1.0, half_used = 3.0;\nfloat lonely = 1.0;\n"
      "struct S { float a; };\nstruct T { float lonely; };\nfloat two(float a, float k) { return a * k; }\nfloat two(int a) { return float(a); }\nfloat gone(float a) { T t; return lonely; }\n"
      "float ring(float a) { return gone(a) + NEVER(a); }\nvec2 only_field(float x) { return vec2(x); }\nlayout(location = 0) out vec4 o;\n// a note\nS s_of(float a) { S s; s.a = TWICE(a) + half_used; return s; }\nvoid main() { o = vec4(s_of(u_a.x).a, u_a.only_field, 0.0, 1.0); }\n";
  const std::string r = reached(g);
  for (const char* in : {"two(float a, float k)", "two(int a)", "#define TWICE", "const float K", "half_used", "struct S", "s_of", "uniform vec4 u_none", "#version", "precision", "layout", "void main"}) ok(r.find(in) != std::string::npos, std::string("stays: ") + in);
  for (const char* out : {"gone", "ring", "NEVER", "lonely", "struct T", "vec2 only_field"}) ok(r.find(out) == std::string::npos, std::string("goes: ") + out + " in\n" + r);
  ok(reached(r) == r, "leaving out twice is leaving out once");
  const std::string cond = "#version 300 es\n#if 1\nint a() { return 1; }\n#endif\nvoid main() { }\n";
  ok(reached(cond) == cond && tight(cond) == cond, "a text with #if stays as it is");
}

struct Maker {   // a random expression as the writer gives it: a bracket round every operation, here and there one too many
  std::mt19937 r;
  explicit Maker(uint32_t s) : r(s) {}
  int pick(int n) { return int(r() % unsigned(n)); }
  std::string sp() { return pick(3) ? " " : ""; }
  std::string leaf() {
    static const char* const L[] = {"a", "b", "e_x", "1.5", "0.25", "7", "0x1f", "1e-07", "2.5e+09", "v.x", "u_c[3]", "(-4)", "(-2.25)", "-c"};
    return L[pick(14)];
  }
  std::string make(int d) {
    if (d == 0 || pick(6) == 0) return leaf();
    std::string s;
    switch (pick(8)) {
      case 0: s = "(" + make(d - 1) + " ? " + make(d - 1) + " : " + make(d - 1) + ")"; break;
      case 1: { static const char* const U[] = {"-", "!", "~", "+"}; s = "(" + std::string(U[pick(4)]) + "(" + make(d - 1) + "))"; break; }
      case 2: s = std::string(pick(2) ? "min(" : "f(") + make(d - 1) + "," + sp() + make(d - 1) + ")"; break;
      case 3: s = "(" + make(d - 1) + ").y"; break;
      default: {
        static const char* const O[] = {"+", "-", "*", "/", "%", "<<", ">>", "<", ">", "<=", ">=", "==", "!=", "&", "|", "^", "&&", "||", "^^", "-", "+", "*"};
        std::string a = make(d - 1), b = make(d - 1);
        if (a[0] == '-') a = "(" + a + ")";
        if (b[0] == '-') b = "(" + b + ")";
        s = "(" + a + " " + O[pick(22)] + " " + b + ")";
      }
    }
    return pick(5) ? s : "(" + s + ")";
  }
};

void random_trees() {
  int differ = 0, again = 0, tried = 0, seen = 0;
  long long before = 0, after = 0;
  for (uint32_t k = 0; k < 20000; ++k) {
    Maker m(k * 7919u + 13u);
    const std::string g = "float f() {\n  float q = " + m.make(1 + m.pick(6)) + ";\n  return " + m.make(4) + ";\n}\n", s = tight(g), a = tree(g), b = tree(s);
    before += (long long)g.size(); after += (long long)s.size();
    if (a != b || a.rfind("no tree", 0) == 0) { if (++differ <= 3) std::fprintf(stderr, "  %s  %s  %s\n  %s\n", g.c_str(), s.c_str(), a.c_str(), b.c_str()); }
    if (tight(s) != s) ++again;
    // control: take out one of the brackets that are left (a group, not a call; not `-(-4)` and `(7).y`, whose brackets stay on purpose)
    std::vector<size_t> groups;
    for (size_t i = 1; i < s.size(); ++i) if (s[i] == '(' && !std::isalnum((unsigned char)s[i - 1]) && s[i - 1] != '_' && !std::isdigit((unsigned char)s[i + 1]) && !std::strchr("-+!~", s[i + 1])) groups.push_back(i);
    if (groups.empty()) continue;
    const size_t at = groups[size_t(m.pick(int(groups.size())))];
    size_t e = at;
    for (int d = 0; e < s.size(); ++e) { if (s[e] == '(') ++d; else if (s[e] == ')' && --d == 0) break; }
    std::string c = s;
    c[e] = ' '; c[at] = ' ';
    ++tried;
    if (tree(c) != b) ++seen; else if (std::getenv("SPARE")) std::printf("SPARE %s   %s", s.c_str(), c.c_str());   // which ones the rules keep without need
  }
  ok(differ == 0, std::to_string(differ) + " of 20,000 random functions have another tree after the brackets went");
  ok(again == 0, std::to_string(again) + " short texts get shorter the second time");
  ok(tried > 10000 && seen * 100 >= tried * 97, "control: one more pair of brackets taken out is another tree in " + std::to_string(seen) + " of " + std::to_string(tried));
  std::printf("  random functions: %lld bytes to %lld; control: %d of %d seen\n", before, after, seen, tried);
}

bool read_file(const std::string& p, std::string& out) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return false;
  std::stringstream ss; ss << f.rdbuf(); out = ss.str();
  return true;
}
std::vector<std::string> texts_of(const std::string& src, GlslText kind) {
  glsl_text_kind() = kind;
  std::vector<std::string> r;
  char* buf = ec_src_buffer(int(src.size()));
  std::memcpy(buf, src.data(), src.size());
  if (ec_load(int(src.size()), 1) >= 0) for (int k = 0; k < ec_shader_count(); ++k) r.emplace_back(ec_shader_glsl(k), size_t(ec_shader_glsl_len(k)));
  glsl_text_kind() = GlslText::Short;
  return r;
}
void every_shader(const std::string& repo) {
  std::vector<std::string> files;
  for (const char* d : {"console/examples/shaders", "console/examples/shaders/lagoon", "console/tests/shaders", "console/tests/shaders_vox", "console/carts"})
    if (DIR* h = opendir((repo + "/" + d).c_str())) {
      while (dirent* e = readdir(h)) { const std::string n = e->d_name; if (n.size() > 6 && n.compare(n.size() - 6, 6, ".ember") == 0) files.push_back(std::string(d) + "/" + n); }
      closedir(h);
    }
  std::sort(files.begin(), files.end());
  ec_set_backend(0);
  int shaders = 0;
  for (const std::string& f : files) {
    std::string src;
    if (!read_file(repo + "/" + f, src) || src.find("@shader") == std::string::npos) continue;
    std::vector<std::string> l = texts_of(src, GlslText::Long); const std::vector<std::string> s = texts_of(src, GlslText::Short);
    // Cairnlight's `land` as it is written is over the 65,536 bytes a program may have (since the living water), so the writer refuses it: there the text without the functions nobody calls is compared
    const bool whole = l.size() == s.size();
    if (!whole) { ok(f == "console/carts/cairnlight.ember", f + ": as it is written it is refused"); l = texts_of(src, GlslText::Reached); }
    ok(l.size() == s.size(), f + ": as many shaders long as short");
    for (size_t k = 0; k < l.size() && k < s.size(); ++k) {
      ++shaders;
      const std::string a = tree(reached(l[k])), b = tree(s[k]);
      ok(a == b && a.rfind("no tree", 0) != 0, f + " shader " + std::to_string(k) + ": the short text is another program" + (a.rfind("no tree", 0) == 0 ? " (" + a + ")" : ""));
      ok(s[k].size() < l[k].size(), f + " shader " + std::to_string(k) + ": the short text is shorter");
      if (f == "console/carts/cairnlight.ember") std::printf("  Cairnlight shader %zu: %zu bytes %s, %zu without the functions nobody calls, %zu short\n", k, l[k].size(), whole ? "as written" : "(as written it is over the limit)", reached(l[k]).size(), s[k].size());
    }
  }
  ok(shaders > 80, "the shaders of the repository were looked at (" + std::to_string(shaders) + ")");
  std::printf("  %d shaders compared\n", shaders);
}
}  // namespace

int main(int argc, char** argv) {
  std::string repo = ".";
  for (int i = 1; i + 1 < argc; ++i) if (std::string(argv[i]) == "--repo") repo = argv[++i];
  by_hand();
  random_trees();
  {
    const std::string deep = "int f(){return " + std::string(200000, '(') + "a" + std::string(200000, ')') + ";}\n";
    ok(tight(deep) == "int f(){return a;}\n", "200,000 brackets in each other");
    const std::string open = "int f(){return " + std::string(200000, '(') + "a;}\n";
    ok(tight(open) == open && reached(open) == open, "brackets that never close: the text stays");
  }
  every_shader(repo);
  if (bad) { std::printf("shader_text_test: FAIL (%d of %d)\n", bad, checks); return 1; }
  std::printf("shader_text_test: PASS (%d checks)\n", checks);
  return 0;
}
