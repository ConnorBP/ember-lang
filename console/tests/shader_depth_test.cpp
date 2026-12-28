// shader_depth_test: a long sum (or deeply nested brackets) in a @shader is accepted, or refused with a plain message, while the cart is loaded on a
// thread with a small stack (1 MB, 512 KB: what some hosts give a secondary thread); it must never crash the host. Each case runs in a child
// process (a crash is then a result, not the end of the test). A cart with a grid filler plus the deep shader checks that a refused load leaves
// no pointer to the load's table of fillers behind. CONTROL: a child that crashes on purpose must be seen as a crash.
// (DEPTH_BT=1 in the environment prints the stack of a crash; DEPTH_ONLY=text runs the cases whose name has it.)
#include <execinfo.h>
#include <signal.h>
#include <pthread.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "ember_console.hpp"
#include "console_shader.hpp"
#include "thin_lower.hpp"

struct Job { std::string src; int rc = 0; std::string diag; bool fillers_left = false; };
static void on_segv(int) { void* bt[40]; const int n = backtrace(bt, 40); backtrace_symbols_fd(bt, n, 2); _exit(111); }
static void* run(void* p) {
  if (getenv("DEPTH_BT")) { static char alt[65536]; stack_t ss; ss.ss_sp = alt; ss.ss_size = sizeof alt; ss.ss_flags = 0; sigaltstack(&ss, nullptr); struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = on_segv; sa.sa_flags = SA_ONSTACK; sigaction(SIGSEGV, &sa, nullptr); }
  Job* j = static_cast<Job*>(p);
  ec_set_backend(1);
  char* buf = ec_src_buffer(int(j->src.size()));
  std::memcpy(buf, j->src.data(), j->src.size());
  j->rc = ec_load(int(j->src.size()), 1);
  j->diag.assign(ec_diag_ptr(), size_t(ec_diag_len()));
  j->fillers_left = ember::console::shader_fillers_set();
  return nullptr;
}
static std::string sum_cart(int terms) {
  std::string e = "x";
  for (int i = 1; i < terms; ++i) e += " + x * 0.5f";
  return "@shader\nfn s(x: f32, y: f32) -> i64 { return (" + e + ") as i64; }\n@on_tick fn tick() { shade(s); }\n";
}
static std::string nest_cart(int depth) {
  std::string e = "x";
  for (int i = 0; i < depth; ++i) e = "(" + e + " + 0.5f)";
  return "@shader\nfn s(x: f32, y: f32) -> i64 { return " + e + " as i64; }\n@on_tick fn tick() { shade(s); }\n";
}
// in a child: load on a thread of `stack` bytes; exit 0 = loaded or refused with a message that is not an internal error, 10 = internal error text, 11 = a pointer left behind
static int child(const std::string& src, size_t stack) {
  Job j; j.src = src;
  pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setstacksize(&a, stack);
  pthread_t t;
  if (pthread_create(&t, &a, run, &j) != 0) return 12;
  pthread_join(t, nullptr);
  if (j.fillers_left) return 11;
  if (j.rc < 0 && j.diag.find("internal") != std::string::npos) return 10;
  if (j.rc < 0 && j.diag.find("too deep") == std::string::npos) return 10;   // the plain words of the depth refusal
  return 0;
}
static std::string chain_cart(int n) {   // q0 calls q1 calls q2 ... : a call graph that is a chain n long
  std::string t;
  for (int i = 0; i < n; ++i) t += "fn q" + std::to_string(i) + "() -> i64 { return " + (i + 1 < n ? "q" + std::to_string(i + 1) + "() + 1" : std::string("1")) + "; }\n";
  return t + "global g: i64;\n@on_tick fn tick() { g = q0(); }\n";
}
// the call graph's longest chain over the facts of 200,000 functions in a line, on a 256 KB stack: the answer is 199,999; and one loop at the end gives -1
static void* graph_run(void* p) {
  const int n = 200000;
  std::vector<int32_t> slots(n);
  std::vector<ember::ThinCallFacts> facts(n);
  for (int i = 0; i < n; ++i) { slots[i] = i; if (i + 1 < n) facts[i].callees.push_back(i + 1); }
  const int32_t d = ember::thin_call_graph_depth(slots, facts);
  facts[n - 1].callees.push_back(5);
  const int32_t loop = ember::thin_call_graph_depth(slots, facts);
  *static_cast<int*>(p) = (d == n - 1 && loop == -1) ? 0 : 10;
  return nullptr;
}
static int graph_child() {
  int res = 12;
  pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setstacksize(&a, size_t(256) << 10);
  pthread_t t;
  if (pthread_create(&t, &a, graph_run, &res) != 0) return 12;
  pthread_join(t, nullptr);
  return res;
}
static std::string filler_cart(int terms) {
  return "@grid(16, 16) @shader\nfn k(x: i64, y: i64) -> i64 { return 1; }\n" + sum_cart(terms) + "\n";
}
static int status_of(const std::string& src, size_t stack) {
  fflush(stdout);
  const pid_t pid = fork();
  if (pid == 0) _exit(child(src, stack));
  int st = 0; waitpid(pid, &st, 0);
  return WIFEXITED(st) ? WEXITSTATUS(st) : 100 + WTERMSIG(st);
}
int main(int, char**) {
  int fails = 0;
  {   // control: the harness sees a crash
    fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0) { signal(SIGSEGV, SIG_DFL); raise(SIGSEGV); _exit(0); }   // (the default action: a sanitizer would take the signal otherwise)
    int st = 0; waitpid(pid, &st, 0);
    const bool seen = WIFSIGNALED(st);
    std::printf("control, a child that crashes on purpose: %s\n", seen ? "seen" : "NOT SEEN");
    if (!seen) ++fails;
  }
  {
    fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0) _exit(graph_child());
    int st = 0; waitpid(pid, &st, 0);
    const int r = WIFEXITED(st) ? WEXITSTATUS(st) : 100 + WTERMSIG(st);
    std::printf("the call graph of 200,000 functions in a line on a 256 KB stack: %s\n", r == 0 ? "ok" : r >= 100 ? "CRASH" : "FAIL");
    if (r != 0) ++fails;
  }
  struct Case { const char* name; std::string src; } cases[] = {
    {"sum of 1,000 terms", sum_cart(1000)}, {"sum of 2,900 terms", sum_cart(2900)}, {"sum of 4,100 terms", sum_cart(4100)},
    {"sum of 20,000 terms", sum_cart(20000)}, {"1,000 nested brackets", nest_cart(1000)}, {"4,100 nested brackets", nest_cart(4100)},
    {"a chain of 3,000 functions", chain_cart(3000)}, {"a chain of 20,000 functions", chain_cart(20000)},
    {"2,900 terms and a grid filler", filler_cart(2900)}, {"1,500 terms and a grid filler", filler_cart(1500)}};
  for (size_t stack : {size_t(1) << 20, size_t(512) << 10})
    for (const Case& c : cases) {
      if (getenv("DEPTH_ONLY") && !strstr(c.name, getenv("DEPTH_ONLY"))) continue;
      const int s = status_of(c.src, stack);
      const std::string r = s == 0 ? "ok" : s >= 100 ? "CRASH, signal " + std::to_string(s - 100) : "FAIL " + std::to_string(s);
      std::printf("%s on a %zu KB stack: %s\n", c.name, stack >> 10, r.c_str());
      if (s != 0) ++fails;
    }
  std::printf("shader_depth_test: %s\n", fails ? "FAIL" : "PASS");
  return fails ? 1 : 0;
}
