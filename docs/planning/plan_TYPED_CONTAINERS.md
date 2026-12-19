# Typed built-in containers (GA-LANG-14): design note

- **Status:** **phase 1 (bounded lists `T[..N]`, zero-default globals, `[v; N]`) is implemented on `feat/typed-containers-phase1`** (see "Phase 1 status" at the end); phases 2-3 (growable lists, maps) are still design only. **Spelling decided 2026-12-17: the user chose option A, which is A1** (`T[..N]`, `T[..]`, `map[K]V`; A2 was rejected by the review below). The other open questions in §10 take the note's recommended answers, as corrected by the review (R2–R4), unless the user overrides one. Phase 1 (bounded lists) is next; phases 2–3 wait for GA-SAFE-03 (batch 2) and for the R3 corrections to be written into §4.
- **Date / base:** 2026-12-17, written against `fd49e36`. Branch `feat/lang-ergonomics-batch-3` has since added `len(x)`/`.len` and `s[a..b]` sub-slicing (GA-LANG-04) and namespaced types (GA-LANG-03); every container design below should reuse them: a typed list borrowed as `T[]` gets `.len`, sub-slicing and the slice escape rules for free.
- **Where it belongs:** `docs/planning/plan_TYPED_CONTAINERS.md`; the queued item is GA-LANG-14 in `docs/ROADMAP.md` section C.
- **Motivation:** the user asked (2026-12-17) to "improve maps and arrays", and then chose spelling A1. The templates non-goal (`docs/ROADMAP.md`, hard non-goals) still stands: user-defined generics stay out of scope, and A1 adds only a closed set of compiler-known container types.
- **Probes (scratch files, not committed; re-create from the quoted snippets):** every program cited in §1 is in `/tmp/claude-1000/s/266555428560/scratchpad/b3/design/probes/`. Each was run with the b3 build of `ember_cli` at `fd49e36` (x64 Linux JIT).

---

## 0. Summary

**The problem.** Scripts have no growable collection of structs, floats, `i32`s, typed enums or strings, and no typed map. Every workaround has a cost:

- fixed-capacity pools plus a count variable, each slot spelled out in the initializer (the console carts);
- manual fixed-stride `i64` encoding in an `array` handle (`self_hosted/`);
- the `array_*` and `map_*` natives, which fail **silently**: out-of-range or wrong-width access returns 0 or does nothing, and a missing key reads as 0.

**Three container kinds, all compiler-known types in the same family as `T[N]` and `T[]`:**

| Kind | What it is | Storage | Needs a runtime? |
|---|---|---|---|
| **Bounded list** | a fixed array plus a length; push/pop up to a capacity `N` | inline, a **value** type like `T[N]` (stack, global or struct field) | no: no heap, quota or natives. Works in console carts as they are today |
| **List** | growable, any POD element | a **handle** into a container store (heap) | yes: a core container store with GA-SAFE-03 quotas and generation-checked handles |
| **Map** | typed keys (numeric first) to any POD value | a **handle** into the same store | yes, same store |

**Two decisions, kept separate on purpose:**

1. **Storage and lifetime (semantics).** The recommendation is §4's core:
   - bounded lists are inline values;
   - lists and maps are handles into a store, freed with `delete` and generation-checked (stale use traps);
   - they become GC-traced later (GA-RT-01) without changing the language.
2. **Spelling (the user's pick: A1, chosen 2026-12-17).** Options A1, A2 and B in §5 are pure spellings of the same semantics. Options C (typed handles over the existing natives) and D (GC-owned containers) are different semantic models, shown for contrast.

**Recommended spelling (option A1):**

```ember
global parts: Part[..256];   // bounded list: capacity 256, starts empty
let trail: Vec2[..] = [];    // growable list
global loot: map[u32]Kind;   // typed map
```

- `T[..N]` reads as "up to N of T", the same `..` reading as batch 3's sub-slice `s[..b]`.
- `T[..]` reads as "any number of T", Jai's spelling for a resizable array.
- `map[K]V` is Go's and Odin's built-in map. Go shipped it for ten years without user generics, so it does not read as a template.
- Operations are free builtins: `push(xs, v)`, `pop(xs)`, `len(xs)` (batch 3), `remove(xs, i)`, `has(m, k)` and so on. Today's method-call sugar already turns `xs.push(v)` into `push(xs, v)`: probe p20, `a.array_push_i64(5)`, works.

**First step needs nothing from batch 2.**

- Bounded lists (phase 1) depend only on batch 3's `len` and sub-slicing.
- Lists and maps (phases 2–3) need GA-SAFE-03's `HandleTable` and OOM trap from batch 2.
- String keys and automatic reclamation (phase 5) need GA-RT-01.

**A safety bug found while writing this.** A `T[]` view of a GC heap box survives the box's collection:

```ember
let v = (*p)[..];
p = null;
gc_collect();
v[0];             // reads freed memory
```

This is pre-existing and untracked (§1.3). Any GC-backed container option depends on fixing it.

---

## 1. What users cannot do today

### 1.1 Probe results

| # | What the user tries | Code (abridged) | Result today |
|---|---|---|---|
| p01 | a growable list of structs | `let xs = array_new(12, 0); array_push_i64(xs, Vec3{...});` | `arg 2 of 'array_push_i64': expected i64, got Vec3` |
| p02 | a list of `f64` | `array_push_f64(xs, 2.5)` | `unknown function 'array_push_f64'` (elements are u8, f32 or i64 only; `ext_array.cpp:293-309`) |
| p03 | a list of `i32` (elem_size 4) with the i64 accessors | `array_new(4, 3); array_set_i64(xs, 0, 7); array_push_i64(xs, 9); array_get_i64(xs,0)*100 + array_length(xs)` | **exit 3**. The set and the push are silently ignored, because elem_size != 8 (`ext_array.cpp:163-178`) |
| p04 | an out-of-range index | `array_set_i64(xs, 5, 42); return array_get_i64(xs, 99);` | **exit 0**. No trap; the read returns 0 and the write is a no-op |
| p05 | `for (x in h)` where `h` is a parameter | `fn sum(h: i64) { for (x in h) ... }` | `for-each iterable must be a slice, array handle, or map/host collection handle (got i64); if this is an array handle, declare it from array_new...`. The element type is a provenance tag on a `let` (`sema.cpp:1920-1965`, `:5494-5510`), not part of the type |
| p11 | the same through a global | `G = array_new(8,0); for (x in G) ...` | the same error: the tag does not survive a global or a struct field |
| p06 | a map with `f64` values | `map_set(m, 1, 2.5)` | `arg 3 of 'map_set': expected i64, got f64` (`ext_map.hpp`: "typed keys/values are a v2 concern") |
| p07 | telling a missing key from a stored 0 | `map_set(m,1,0); map_get(m,1) + map_get(m,2)` | exit 0. Both read 0 (TYPE_SYSTEM §14) |
| p08 | a list of a typed enum | `array_push_i64(xs, Color::Blue); let c: Color = array_get_i64(xs, 0);` | `let type mismatch (Color = i64)`. The enum type is lost, and int→enum is rejected |
| p09 | pass an array handle where a slice is expected | `total(a)` with `fn total(s: i64[])` | `arg 1 of 'total': expected i64[], got i64`. A handle cannot be borrowed as a slice |
| p14 | string keys | `map_set(m, "hp", 10)` | `expected i64, got u8[]`. Scripts hash keys by hand |
| p10 | a pool global without spelling out every slot | `global parts: Part[4];` | `parse error: expected '='`. Every slot needs a literal |
| b02 | a large buffer as a fixed array | `let mut a: i64[100000];` / `global A: i64[100000] = [0];` | `frame size (800000 bytes) exceeds the per-frame budget (32768 bytes)` (`sema.cpp:114`) / `array literal for i64[100000] needs 100000 elements, got 1` |

Two more problems:

- **The guide states something false.** `docs/guide/20-api/50-arrays.md:15` says "the host reclaims the buffer when the handle is no longer reachable". Handles are never reclaimed before `reset()` (GA-RT-01).
- **Maps and arrays behave differently.**
  - `MAX_MAPS` caps maps at 100000 (`ext_map.cpp:37`); arrays have no handle quota at all.
  - Both stores are process-wide and take a mutex on every operation (`ext_array.cpp:147-178`).

### 1.2 How in-tree code works around it

- **Console carts** (`console/carts/*.ember`) are interpreted on the Pocket handhelds and in the web console. They register only `ext_math` and the console natives (`console/core/console_device.cpp:1108-1111`), so they have no array, map, string or GC.
- **Structure-of-arrays pools with a count.**
  - `homefire.ember:343-347` declares `ob_k/ob_x/ob_y/ob_r: i64[24]` and `ob_n`.
  - Removal shifts every column by hand (`:3214-3216`), and append is `ob_k[ob_n] = k; ... ob_n += 1;` (`:4320-4321`).
- **Struct pools with an `active` flag and a linear scan to spawn.** `mosskeep.ember:2778-2820` has `projs: Proj[12]`, initialized with 12 spelled-out `Proj { active: 0, x: 0, ... }` literals. `spawn_proj` scans for a free slot (`:2885-2897`).
- **Views bound before loops.** Large global arrays are bound to `T[]` views first ("always slice-bound before loops!", `cinder_run.ember:251`, `:2106-2110`).
- **The self-hosted compiler.**
  - `self_hosted/lex.ember:9-33` stores each token as six `i64`s in an `array` handle ("ember's type system has no growable array-of-struct").
  - `get_token` rebuilds a `Token` struct from the flat store (`:844-907`).
  - `self_hosted/codegen.ember:62-69,149-203` keeps a dozen more stride-N tables.
  - Name lookups are linear scans, because maps cannot take string keys (`self_hosted/sema.ember:48`).

### 1.3 Pre-existing safety bug: a view of a GC box outlives the box (RESOLVED by rejection, `fix/gc-box-view-uaf`)

**Resolved.** Sema now rejects a view (`[..]`, `[a..b]`, `[a..]`, `[..b]`) of a fixed array or bounded list whose storage is inside a GC object, unless the view is the direct base of an index and carries a bound (the plain `[..][i]` is rejected: GCV-1; `pop(L)[..]` is classified through its lowered form: GCV-2; a view of a view stays GC storage, so a view of an element reached through an exempt indexed view is rejected too: GCV-5). See `docs/spec/TYPE_SYSTEM.md` section 4. `delete` frees at once, so rooting could not have covered p17. The text below describes the bug as found; p12 now fails to compile (copy first: `let a = *p; total(a[..])`) and p13 reports the new error.

`new T[N]()` creates a GC heap box. `(*p)[..]` makes a `T[]` view of it (p12 runs and returns 42). Sema classifies the view as a stack view, so it cannot be returned. But the view is not a GC root.

```ember
// p16_gc_view_uaf.ember: exit 99 (expected 7). The same with the full --passes list.
fn main() -> i64 {
    let mut p = new i64[64]();
    (*p)[0] = 7;
    let v = (*p)[..];
    p = null;                    // p17: `delete p;` instead of this line: also 99
    gc_collect();                // the box is freed; v still points into it
    let mut q = new i64[64]();   // reuses the block
    (*q)[0] = 99;
    return v[0];                 // reads q's element through the freed view
}
```

- It is not in GAP_ANALYSIS, TODO or the specs, and no fixture covers `new T[N]`.
- Probe table before the fix (x64 JIT; no passes and the full spec agreed, and the interpreter agreed on those it was run on):

  | Probe | Shape | Result |
  |---|---|---|
  | p16, p17 | `(*p)[..]` + `p = null` / `delete p` + collect | 99 |
  | v01, v02 | `(*p)[2..10]`, `(*p)[1..]` + delete | 99 |
  | v03, v04, v17 | `o.arr[..]`, `o.inner.arr[..]` through a `*S` | 99 (v04 with delete: 0 with the full spec) |
  | v30, v20 | `(*p)[1].arr[..]`, box of structs | 99 |
  | v05 | view passed to a callee that nulls the global and collects | 99 |
  | v07, v12, v29 | view in a local struct, view of a view, ternary of views | 99 |
  | v08, v21 | coroutine / thread worker holding a view | 99 |
  | v18, w07 | `for (x in (*g)[..])` with a collect mid-loop | 106 |
  | v13 | auto-collect, no `gc_collect()` | 99 |
  | y02-y04 | `(*mk())[..]`, `mk().arr[..]`, `(*h.b)[..]` | 99 |

  Already safe: `for (x in *g)` / `g.arr` (sema desugars to per-iteration indexing, traps cleanly), and indexing whose index expression collects (`(*g)[f()]`, `g.parts[f()]`: the base `*T` stays spilled in a GC slot until the access) on the ThinIR backends (x64, ARM64, interpreter); the Win64 tree-walker keeps an unscanned interior address on the native stack and is still exposed (TODO.md). Lambdas cannot capture a slice, and a stack view cannot be stored in a heap object or global. On the console `new`/`delete`/`gc_collect` are unavailable, so no cart is affected; no tracked source used a GC view.
- It needed its own item. Possible fixes were:
  - keep a `*T` box rooted while a view derived from it is live in the frame;
  - or reject views of GC-box contents.
- It gates option D (GC-owned containers) and phase 5.

---

## 2. Constraints

1. **Non-goal: no templates and no user generics** (`ROADMAP.md:1307-1325`, GAP §8).
   - The container kinds are a closed, compiler-known set, like `T[N]`, `T[]`, `*T` and `fn(A) -> R`.
   - Users cannot declare parameterized types or functions.
   - Builtins such as `push` work on every element type because the compiler knows the container. This is the same way `a[i]` already works on every `T[]`.
2. **Compatibility.**
   - `array_*`, `map_*`, `map_key_at` iteration, the host-iterable hook (`register_host_iterable`, `sema.cpp:22-61`) and the `ext_*` stores keep working unchanged.
   - Existing carts behave the same and produce identical frame hashes.
   - Serialized ThinOp IDs and the `.em` format stay stable: new ops are appended (`thin_ir.hpp:130-185`), and new `.em` type flags bump the format version.
   - The customizable pass pipeline keeps working.
3. **Every backend.** x64 and ARM64 ThinIR emitters, the interpreter (web IDE, web console, Pocket, future iOS), and the legacy Win64 tree-walker.
   - The tree-walker compiles every function that contains for-each, match or defer (`codegen.cpp:6034-6082`).
4. **Console hosts.**
   - No GC (`use_gc_env = false`, `console_runtime.cpp:260`).
   - Globals are one block of at most 1 MiB (`ember_console.hpp:40`).
   - Reset is a `memcpy` of the initial globals image (`console_runtime.cpp:687`).
   - A hot swap (`migrate()`, `:430-500`) keeps a global (a `memcpy`) only when its type string, size, array lengths and struct fingerprint are unchanged. `plain_type` (`:366-377`) rejects slices, lambdas, fn handles and opaque handles, so a global holding any handle is reset on a hot swap today.
   - Anything heap-backed must reset and migrate in step with that image.
   - The 32 KiB per-frame budget applies (`sema.cpp:114`).
5. **The interpreter's native-call path, read from the code** (`thin_interp.cpp:1599-1680`). Each `CallNative`:
   - does a string-keyed `unordered_map` lookup of the native by name (`:1614`);
   - builds a heap `std::vector` of arguments (`:1624`);
   - uses a typed dispatch;
   - and then the extension itself takes its process-wide mutex.

   Ordinary ops are not free either: every vreg read is an `ic.vregs.find` (`:1874`). GA-PERF-05 measured script calls at about 200 ns, and `unordered_map` plus allocator at 47–63% of cart tick time. Nobody has measured one native call against a short inline op sequence in the interpreter: that is a phase 2 gate. Two consequences that do not depend on the numbers:
   - A container whose every element access is a native call stays on today's `array_get_*` path.
   - Natives cannot return a `T[]` on the interpreter: the slice return is a stub (`:1670-1676`), and the console `shape_ok` rejects it (`console_device.cpp:1131`). So a "native returns a view" design does not work there.
6. **Composition with batch 3 and later work.**
   - **Batch 3:** `len(x)` (user definitions shadow it) and sub-slices `s[a..b]` that have exactly the source's slice type. Container views must therefore be plain `T[]`, so batch 2's const-slice rules apply unchanged.
   - **GA-DIAG-04 trap locations:** container traps are ordinary trap sites.
   - **GA-SAFE-07 typed IR verifier:** "a BoundsCheck dominates every IndexAddr" and provenance checks. Container element access must be BoundsCheck plus IndexAddr over a base with a declared provenance.
   - **GA-PERF-05 interpreter rewrite:** benefits automatically if access lowers to plain ops.
   - **GA-PERF-07:** budget charges only real copies.
7. **Batch 2 interfaces assumed here** (the batch-2 branches are still at `fd49e36`, so `HandleTable` does not exist yet). This note assumes GA-SAFE-03 delivers:
   - (a) a `HandleTable<T>` with `(generation<<32 | index)` handles that fail closed on stale use, with a trap reason (written `StaleHandle` below; `NullDeref` if batch 2 reuses it);
   - (b) per-context byte and handle quotas and `TrapReason::OutOfMemory`;
   - (c) per-context `reset()`.

   Typed containers additionally need:
   - (d) slots that do not move while code runs, chunked or reserved up to the handle quota;
   - (e) the slot array's base and size readable from emitted code through two fields appended to `context_t`'s POD prefix (`context.hpp:134+`), so a handle resolves without a lock or a native call.

   If batch 2 ships a process-wide table behind a mutex, the container store keeps its own per-context table that follows the same handle format, quota accounting and traps.

---

## 3. Element types ("POD"), copy semantics, and the builtin set

### 3.1 What may be an element, a value or a key

| Type | Element / value | Map key | Phase |
|---|---|---|---|
| `bool`, `i8..i64`, `u8..u64` | yes | yes | 1–3 |
| `f32`, `f64` | yes | **no** (NaN ≠ NaN, ±0) | 1–3 |
| typed enums (`enum E : T`) | yes, keeps its type | yes | 1–3 |
| by-value structs and `T[N]` built from allowed types | yes | struct keys with only integer and enum fields: later (open question 12) | 1–3 |
| opaque handles (`string`, `vec3`, ...) | yes (an 8-byte handle; the store does not own the target) | no: `string` keys are content keys in phase 5 | 1–3 |
| `fn(...)` handles | yes (validated at call, as today) | no | 1–3 |
| bounded lists `T[..N]` | yes (inline value) | no | 1–3 |
| list and map handles (nesting) | yes (8-byte handle, aliasing) | no | 2–3 |
| slices `T[]` | **no**: a stored view could outlive its frame. This matches the existing rule "cannot store a stack-derived slice into heap-allocated ..." | no | — |
| lambdas | **no** (the env pointer is frame or GC memory) | no | revisit in phase 5 |
| `*T` GC references | **no** until the store is GC-traced | no | 5 |

### 3.2 Copy and assignment

- **Bounded list `T[..N]`:** a value, exactly like `T[N]`.
  - **Phase 1 (R7 correction):** a bounded list is **not passable or returnable by value**, exactly like `T[N]` ("pass `c[..]`"); open question 13 is gone. Assignment between lists of one type copies the length and all `N` slots. A struct that contains a list is an ordinary struct: it is passable and returnable, and the copy includes `len` and all `N` slots.
  - The idiom for "a helper that appends" is a global, or a view-taking fn that writes elements.
- **List and map:** handle semantics, like `*T` and today's handles.
  - `let ys = xs;` aliases.
  - `clone(xs)` copies one level.
  - Handles fit in struct fields and globals and travel by value.
- **`const`:** a `const` bounded list is a constant value, so no mutating builtin applies to it. For lists and maps, whether a `const` binding forbids mutating builtins through that name depends on batch 2's deep-const rule (open question 9).

### 3.3 Builtins

These are free functions. Method-call sugar gives `xs.push(v)` automatically. A user definition with the same name shadows the builtin, with the same rule batch 3 uses for `len`. **Phase 1 (R7 correction): builtins are type-directed**: they apply only when argument 1 is a bounded list, so a user `fn push(a: i64, ...)` keeps working. The collision inventory is: `cap` as a variable name in carts (a local or global named `cap` still resolves to the variable), `values`, and user fns named `get`, `pop`, `clear`, `len` (including namespaced ones such as `ns::clear`, and fn-handle fields called `s.push(1)`); fixtures `valid_blist_user_fn_collisions`, `valid_blist_handle_field_collisions`, `valid_blist_len_user_fn` and `valid_blist_user_cap_fn` pin them. In-tree, `fn pop` appears once (`console/tests/fixtures/docs_insert/hard3.ember:6`) and `fn clear` once, inside a namespace; `push`, `insert`, `remove`, `has` and `reserve` have no definitions.

| Builtin | Bounded `T[..N]` | List | Map | Errors |
|---|---|---|---|---|
| `len(c) -> i64` | live length | live length | entry count | — |
| `cap(c) -> i64` | `N` (compile-time) | current capacity | — | — |
| `c[i]`, `c[i] = v`, `c[i].f += 1` | element `i` | element `i` | `c[k]`: value for key `k` (read traps if missing; write inserts) | `BoundsCheck` on `i >= len`; map: missing key (open question 3) |
| `push(c, v)` | append | append (grows) | — | bounded and full: `BoundsCheck` (open question 2); over quota: `OutOfMemory` |
| `pop(c) -> T` | remove and return last | same | — | empty: `BoundsCheck` |
| `insert(c, i, v)` / `remove(c, i)` | ordered shift, `0 <= i <= len` / `< len` | same | `remove(m, k)` removes a key (no-op if missing) | `BoundsCheck` |
| `remove_swap(c, i)` | O(1): move the last element into `i` | same | — | `BoundsCheck` |
| `clear(c)` | length 0 | length 0 (keeps capacity) | no entries | — |
| `reserve(c, n)`, `resize(c, n)` | — | capacity, or length with zero fill | `reserve` only | `OutOfMemory` |
| `has(m, k) -> bool`, `get(m, k, dflt) -> V` | — | — | lookup without trapping | — |
| `clone(c)` | (plain assignment copies) | new list | new map | `OutOfMemory` |
| `c[..]`, `c[a..b]`, `c[a..]`, `c[..b]` | `T[]` view of live elements | `T[]` view (§4.3) | — | `BoundsCheck` (batch 3 rules) |
| `for (x in c)` | elements | elements | keys (§4.5) | — |
| `delete c;` | — | free now; the variable becomes null | same | stale aliases trap `StaleHandle` |

---

## 4. The recommended semantic core (shared by spellings A and B)

### 4.1 Bounded lists `T[..N]`: an inline value with no runtime

- **Phase 1 status of the invariant (R7 correction).** The invariant is `0 <= len <= N`. What protects it: `.len` is read-only to source code, `items` cannot be named, and storage starts zeroed. But the `.em` globals image, host writes and data races are untrusted and can forge `len`, so **every element access makes two checks on one loaded `len`: `len <=u N`, then `i <u len`**. Cost claim: two compare-and-branch checks per element access; a fixed array costs one. A global initializer is baked into the globals image (no run-time code) and the zero state of globals and locals is pinned by fixtures (`valid_zero_global_all_types`, `valid_blist_local_reentry`, `valid_zero_local_loop_reentry`).
- **Representation.** Sema treats `T[..N]` as a synthesized struct `{ len: i64; items: T[N] }`. A canonical internal name keeps `Type::same` nominal across modules.
- **What the struct representation gives for free:**
  - layout, `sizeof`, by-value copy, struct-field and global positions, the hidden-pointer ABI;
  - aggregate globals, and console hot-swap migration: `migrate()` keeps a global whose type, size, array lengths and struct fingerprint are unchanged (`console_runtime.cpp:430-500`). A bounded list whose element type and capacity are unchanged is therefore kept with its contents. A capacity change changes the synthesized struct, so the global resets to empty (a phase 1 test checks both);
  - `.em` signatures (structs are encoded by name).

  No new emitter code is needed.
- **Zero value = empty.**
  - `global parts: Part[..64];` needs **no initializer**: the all-zero image is an empty list. This alone removes the 12-literal pool initializers seen in mosskeep.
  - `= []` is also accepted, and `= [a, b]` gives a partially filled list.
  - Console Reset (a `memcpy` of the initial image) therefore restores an empty pool.
- **Builtins lower to existing places and ops,** in `thin_lower` and in the tree-walker. For example, `push(c, v)` is `c.items[c.len] = v; c.len += 1;`: the existing fixed-array bounds check on `items[len]` is the "full" trap.
- **Indexing reuses batch 3's sub-slice.**
  - `c[i]` is `c.items[..c.len][i]`: the batch-3 sub-slice check `len <= N`, then the ordinary slice check `i < len` (two checks; see the phase 1 note above, and the view-index fast path in thin_lower that does both on one `len` value without building the slice).
  - `c[..]` is `c.items[..c.len]`.
  - The bounds-elim pass already reasons about both checks.
- **No new ThinOps, no natives, no quota, no GC.** The only limits are the 32 KiB frame budget for locals and the 1 MiB console globals block.
- **No views through GC refs (R2.6, phase 1).** `p.list[..]` where the list lives in a GC object or box is a sema error ("inside a GC object"): index it instead. The hole is closed for fixed arrays too: one rule (`gc_storage`) covers lists and fixed arrays, including through nested fields and elements (`o.inner.arr[..]`, `(*p)[1].arr[..]`, `GRID[i].cells[..]`) and ternary arms; a view that is directly indexed (`p.a[..5][4]`) is exempt (`fix/gc-box-view-uaf`).
- **Views** follow the existing `T[N]` rules exactly:
  - a view of a local is a stack view (cannot be returned or stored to a global);
  - a view of a global is a global view (returnable).
  - The capacity never moves, so a view can never dangle while its storage lives. After a `pop`, a view may show a stale element, but never freed memory.

### 4.2 Lists `T[..]` and maps: handles into a core container store

**Where the runtime lives.**

- A new core TU, `src/containers.{hpp,cpp}`, not an extension, so every host has it.
- Its internal natives (`__ember_ctr_*`, `__ember_map_*`) are registered by one new core helper, `register_core_natives(m)`, that every host's native table calls: `ember_cli`, `ember_wasm`, the console's `build_native_table` (`console_device.cpp:1108`), `game_host`, and the test harnesses. This is unlike `__ember_gc_*`, which come from `ext_gc` and are therefore missing on the console. The console and WASM builds get containers without registering an extension.
- Existing carts are unaffected because they never name a container type.
- The console runtime clears the store on Reset and keeps it across a hot swap (phase 2 work in `console_runtime.cpp`).
- Today `migrate()` resets every handle-typed global on a hot swap, because `plain_type` rejects opaque handles (`:366-377`). Phase 2 extends it: a list or map global whose element (and key) type fingerprint is unchanged keeps its handle, and the store survives the swap. Any other list or map global is reset, and its container is freed.

**Handle and header.**

- A handle is a GA-SAFE-03 handle (`generation<<32 | index`) into a per-context slot table. 0 is the **null handle**, which reads as an empty container.
- Each slot holds a header: `{ data ptr, len, cap, elem_size, flags (viewed), mod_count, owner context id }`.
- A null handle resolves to a static all-zero header, so reads need no null branch: `len` is 0, an index traps `BoundsCheck`, and iteration does nothing.
- A generation mismatch traps `StaleHandle`, and so does a foreign owner (a handle used by another context).

**Allocation.**

- In function bodies, `[]` and `[a, b, c]` with a list or map target type allocate eagerly.
- A **global** of list or map type may only be `[]` or omitted, and it starts null. The first mutating builtin (`push`, `insert`, `m[k] = v`, `reserve`) is lowered on the place, so it can write the new handle back into the global, field or local.
- Globals therefore never hold handles in the console's initial image, and Reset stays a plain `memcpy` plus a store reset.
- The one aliasing footgun: `let ys = xs;` taken while `xs` is still null does not see a later lazy allocation. This is Go's nil-slice behaviour. It applies only to null globals and fields (open question 6).

**Growth.**

- Capacity doubles.
- Buffers come from the store's allocator and count against the context's byte quota. Headers count against the handle quota.
- The per-container cap stays at 1 GiB, as today.
- Over quota is a recoverable `OutOfMemory` trap. A silent null is never returned.

**Lifetime.**

- `delete xs;` reuses the keyword that frees `*T` today. It frees the buffer, bumps the slot generation, and sets the variable to null. Stale aliases trap.
- Anything not deleted is freed by the context's store `reset()`: at the end of an `ember run`, on console Reset, or by the host.
- Phase 5 adds GC tracing when the GC runtime is on (§9): the compiler knows the type of every list and map slot, so frame maps can report them **precisely**, which today's i64 handles cannot do.

**Concurrency.**

- The store is per-context, and access is lock-free on the fast path.
- **Legacy `thread_spawn` workers** share the parent's context but run under its `call_mutex` hand-off (`extensions/thread/ext_thread.cpp:313-364`, `:615-622`), so only one thread runs script code on a context at a time. The store needs no lock for them: the mutex orders the accesses.
- **Keyed workers** own their own context (`ext_thread.hpp`, §6.6 comment). So does any host that runs one `context_t` per thread over shared compiled code, and therefore shared module globals (ROADMAP.md:720-728). A list or map handle stored in a module global and used from such a worker traps on the owner check, instead of racing a reallocation (open question 10). Values cross threads through the `ext_sync` queues, which copy.

### 4.3 Borrowing a list as `T[]`

`xs[..]` and the batch-3 sub-slices `xs[a..b]` have type `T[]`, exactly the element slice type, so every slice-taking function and native accepts them.

**Escape class: frame-bound.**

- `is_local_array_view` (`sema.cpp:2155`) classifies a list view like a stack view: it cannot be returned, stored to a global, stored into a struct reachable from a global, a heap object or a container, or retained by a callee.
- `compute_borrow_retain` propagates the class through calls that hand a slice parameter back.
- So every live view is referenced only from the frame that created it or from frames above it.

**Growth and free cannot leave a view dangling.**

- Each header has a `viewed` flag, set when a view is taken (one store).
- Each context has a *view depth*: incremented in the prologue of functions that contain a list view, decremented in their epilogue, snapshotted at `TryCatch` and restored at `CatchEntry`, and cleared on trap or host return.
- When a buffer is replaced (growth, shrink, `delete`), it is freed **immediately** unless the list is flagged and the view depth is nonzero. Otherwise it is retired to a per-context limbo list.
- The limbo list is freed when the view depth returns to 0, and in any case when the outermost call returns.
- Limbo bytes count against the quota. With doubling, the limbo of one growing list is at most its live size.
- The resulting semantics are Go's after `append`: a view taken before a push may show stale contents, but it never reads freed memory.
- A simpler fallback, if the counter proves awkward on a backend: retire everything until the outermost call returns.

**Coroutines.** A view held across `yield` keeps the creator frame live, so retirement lasts until the coroutine finishes (open question 11).

**Element places.**

- `xs[i]` as an lvalue (`xs[i].hp -= f()`) resolves the element address after evaluating the right-hand side and the index.
- No call may run between resolving the address and using it. The lowering enforces this order for container places only, so slice and array lowering is unchanged.

**Maps have no slice view.** Their storage is not contiguous. `keys(m)` and `values(m)` returning new lists are a phase 4 candidate.

### 4.4 Bounds checks and errors

These replace today's silent results:

- out-of-range index, `pop` on an empty list, and `push` on a full bounded list trap `BoundsCheck`, as `a[i]` does today;
- a stale or foreign handle traps `StaleHandle`;
- over quota traps `OutOfMemory`;
- a missing map key on a read traps, with a new appended reason `MissingKey` (open question 3). `has` and `get(m, k, dflt)` are the non-trapping forms.

The bounds-elim pass may remove a list check only when it proves `i < len` and no call or container mutation lies between the proof and the access.

### 4.5 Iteration

**Lists and bounded lists:** `for (x in xs)` binds a copy of element `i`. **Phase 1:** for-each over `T[..N]` and `T[N]` (a variable path) is desugared in sema into an index loop that re-reads `len` every iteration, so one implementation serves every backend; for-each over a fixed array was rejected before.

- `i` runs from 0 while `i < len(xs)`, and `len` is **re-read each iteration**: these are C loop semantics.
- A `push` in the body is visited, and a `remove` shifts later elements.
- Every element read is a fresh, bounds-checked access, so the loop is memory-safe under any mutation in the body.
- `for (x in xs[..])` iterates a snapshot view instead.
- LICM may hoist the header loads when the body has no call and no container mutation.

**Maps:** `for (k in m)` yields keys in **insertion order** (open question 4).

- The table is an insertion-ordered compact dictionary: a dense entries array plus an index table.
- Assigning `m[k] = v` for an existing key during the loop is allowed.
- A structural change (a new key, `remove`, `clear`, `delete`) traps `ConcurrentModification`: the header's `mod_count` is compared each iteration (open question 11).
- The idiom for removing during a scan is to collect the keys in a list and remove them after the loop.

**Existing iterables keep their behaviour.** The `array_new` provenance kind and `map_new`'s ascending `map_key_at` iteration are unchanged.

### 4.6 Quotas, budget, threads

- **Quotas:**
  - list and map bytes (headers, buffers, limbo) use the GA-SAFE-03 per-context byte quota;
  - headers use the handle quota;
  - bounded lists use no quota.
- **Budget:** slow paths (grow, `insert`, `remove`, rehash, `clone`) charge the budget in proportion to the bytes they move, as GA-PERF-07 proposes. The fast paths are ordinary instructions under the existing back-edge checks.
- **Threads:** a list handle cannot be used across contexts (owner check). Values cross threads through the `ext_sync` queues, which copy.

### 4.7 Interop with `array_*` and `map_*`

- The `ext_array` and `ext_map` stores, natives, provenance tags and `for (x in h)` behaviour do not change.
- There is **no implicit conversion** between an `i64` handle and a typed container. The two worlds are separate, so existing semantics cannot shift.
- Every native that takes a `T[]` (`string_from_slice`, the console's `music(u8[])`, the I/O natives) accepts a list view `xs[..]`. This is the main interop path.
- Phase 4 adds a copying bridge, if wanted, from an `array<u8>` handle to `u8[..]` (`ext_io`'s `file_read_bytes` returns such a handle), plus a migration guide.
- The `map_*` natives stay the i64→i64 tool, and `map[i64]i64` is the typed replacement.

### 4.8 Lowering (what each backend sees)

**Bounded list.** The synthesized struct plus existing ops (§4.1). Zero new ops.

**List element access:**

1. `hdr = HandleResolve(h)`, one appended ThinOp:
   - decode the index, check it against `ctx->ctr_nslots`, compare the generation and the owner, and trap on a mismatch;
   - null maps to the empty header;
   - inline in x64 and ARM64 (about 6–8 instructions), one dispatch in the interpreter, a helper call in the tree-walker.
2. `LoadFrame [hdr+len]` and `LoadFrame [hdr+data]`: the existing indirect-load form, `LoadFrame` with a base vreg and `field_off` (`thin_lower.cpp:2911-2922`).
3. `BoundsCheck`.
4. `IndexAddr`.
5. `LoadFrame` or `StoreAddr`.

`*T` access already has this shape: a guard op (`GcDerefCheck`), then indirect loads and stores through the checked pointer. Steps 2–5 are existing ops, so only step 1 is new.

- **The fallback without the new op** is a `CallNative __ember_ctr_resolve(h) -> i64` that returns the header address. It is portable and needs no emitter work, but every access pays a native call. That is fine for the tree-walker. For the interpreter, the choice follows the phase 2 measurement (§4.9).
- **`push` fast path:** inline `len < cap`, then store the element and `len + 1`. Otherwise `CallNative __ember_ctr_grow(h, ...)` and retry.
- **Other operations** are natives taking i64 words, which every interpreter dispatch shape already supports: `insert`, `remove`, `clear`, `reserve`, `clone`, `delete`.
- **Maps.** `__ember_map_find(h, key) -> entry address or 0` and `__ember_map_slot(h, key) -> entry address` (inserting). The value is then loaded or stored inline at the returned address. Hashing is native on every backend; a lookup is about one native call even in the interpreter.

**Passes.**

- `thin_effects` classifies the `__ember_ctr_*` and `__ember_map_*` natives as writing container memory, so LICM and GVN do not move header loads across them.
- `HandleResolve` is a guard: it is side-effecting for DCE, like `GcDerefCheck`.

**The GA-SAFE-07 verifier** gains one provenance kind, "container buffer loaded from a resolved header". `BoundsCheck` still dominates `IndexAddr`.

**`.em` files.**

- In phase 2, container types are rejected in cross-module (`.em`) signatures, as lambdas are today (`em_type_codec.hpp:16-38`).
- Phase 4 adds flag bits for them (bits 5–7 are free) with a format-version bump.
- Inside one module, functions serialize normally.

**Win64 tree-walker** (`codegen.cpp`):

- index and store go through the resolve helper plus its existing `*T` indirect-load and indirect-store support;
- builtins are native calls;
- for-each over a container is the index loop of §4.5.

It is slower, correct, and exercised by CI through the "one copy inside a function with match or defer" fixture rule. Desugaring container for-each into a `while` in sema would also keep functions without match or defer on the IR path.

### 4.9 Cost model

**x64 JIT, measured** (loaded shared host, indicative only). 100 000 reads of `i64` elements (`design/probes/b01_handle_sum.ember`, `b02_slice_sum.ember`, `ember bench --iters 40`):

| Access | `-O0` (no passes) | full `--passes` list |
|---|---|---|
| `array_get_i64(h, i)` (native call plus mutex) | 8.4 ns per element | 8.0 ns |
| `s[i]` on a `T[]` (inline bounds check plus load) | 2.9 ns | 2.1 ns |

**Phase 1 cost (measured by `--dump`, 2026-12):** a bounded list element access is two compare-and-branch checks (`len <= N`, `i < len`) plus the load; the fixed-array view fast path `a[..n][i]` shrank 924/732 to 646/544 bytes (no passes / full passes). A list read under §4.8 is a slice read plus a resolve and two header loads (hoistable). Expect it to land near the slice figure, not the native one. This is an estimate, to be measured in phase 2.

**Interpreter: unmeasured.** No interpreter runner was available to this run. What is known:

- A slice read is about 3 dispatches (`BoundsCheck`, `IndexAddr`, load). A list read is about 6 (plus resolve and two header loads).
- Today's `array_get_i64` is one `CallNative`. By code reading, that is a by-name native lookup, a heap argument vector, a typed dispatch, and the extension's mutex (§2.5).
- Every ordinary op also pays `unordered_map` vreg lookups until GA-PERF-05's rewrite. So six inline ops may not beat one native call today; after the rewrite (compact pre-decoded ops), they should.
- **Phase 2 gate:** measure a slice read, an inline `HandleResolve` list read, a native-resolve list read and `array_get_i64` in the interpreter on desktop, and on the Cortex-A35 if possible. Choose the interpreter lowering from the numbers and record them in this plan.
- Whatever the numbers, the op form is what GA-PERF-05's rewrite can make cheap; a native call keeps its marshalling cost.
- Map lookups stay one native call either way (the hash work is native).

**Console carts.**

- A bounded list costs what the hand-written pool-plus-count code costs today: the same loads, one bounds check against `len` instead of `N`, and no native calls. That matters on the Cortex-A35 handhelds, where GA-PERF-05 is still open.
- Lists and maps in carts cost a resolve per access and quota bookkeeping. They need the phase 2 console wiring.

---

## 5. Options (the user picks the spelling)

Options A and B carry §4's semantics unchanged and differ only in spelling. C and D are different semantic models, each with its own table. All four keep the bounded list `T[..N]`, because a bounded list is an array, a value type that belongs with `T[N]`.

The same program is written in each spelling: a particle pool, a growable trail of `Vec2` structs, and a loot map from cell ids to a typed enum.

### Option A: array-family suffixes plus a Go/Odin map (recommended: A1)

```ember
struct Vec2 { x: f32; y: f32; }
struct Part { pos: Vec2; vel: Vec2; life: i32; }
enum Kind : u8 { Coin, Gem, Key }

global parts: Part[..256];        // bounded: capacity 256, empty, no initializer list
global trail: Vec2[..];           // list: null (empty) until the first push
global loot:  map[u32]Kind;       // A1. (A2 spells it  Kind[u32])

fn spawn(at: Vec2) {
    if (len(parts) < cap(parts)) {
        push(parts, Part { pos: at, vel: Vec2 { x: 0.0, y: -1.0 }, life: 60 });
    }
}

fn step() {
    let mut i: i64 = 0;
    while (i < len(parts)) {
        parts[i].pos.y += parts[i].vel.y;
        parts[i].life -= 1;
        if (parts[i].life <= 0) { remove_swap(parts, i); } else { i += 1; }
    }
    push(trail, parts[0].pos);              // traps BoundsCheck if parts is empty
    if (len(trail) > 64) { remove(trail, 0); }
}

fn lowest(ps: Part[]) -> f32 {              // any view: pool, list, fixed array
    let mut y: f32 = 1000.0;
    for (p in ps) { if (p.pos.y < y) { y = p.pos.y; } }
    return y;
}

fn pick(cell: u32) -> i64 {
    if (!has(loot, cell)) { return -1; }
    let k: Kind = loot[cell];
    remove(loot, cell);
    return k as i64;
}

fn tick() -> i64 {
    step();
    let a = lowest(parts[..]);              // bounded view (global view: returnable)
    let b = lowest(parts[1..len(parts)]);   // batch-3 sub-slice
    loot[17] = Kind::Gem;                   // inserts (lazily allocates the map)
    let mut n: i64 = 0;
    for (cell in loot) { n += cell as i64; }
    return n + pick(17) + (a as i64) + (b as i64);
}
```

**A2:** the same, with maps spelled D-style `V[K]` (`Kind[u32]`, `i64[string]`), so all three kinds are suffixes.

| Aspect | A1 `T[..N]`, `T[..]`, `map[K]V` | A2 `T[..N]`, `T[..]`, `V[K]` |
|---|---|---|
| Reads as generics? | no: an array suffix family plus Go's pre-generics built-in map | no: a pure array family |
| Parser (`parser.cpp:77-215`) | suffix loop: `[` `..` IntLit `]` gives bounded; `[` `..` `]` gives a list. Type start: Ident `map` followed by `[` then a type is a map. `map[4]` (an IntLit) keeps meaning "array of struct `map`" | suffix loop: `[` then a type keyword or type Ident gives a map. Array sizes are IntLit-only today (`parser.cpp:185+`), so there is no ambiguity until `T[N]` accepts named consts; then sema decides by name kind |
| Today | every form is a parse error (`expected integer array size`), so the change is purely additive | same |
| Collisions | `map` in type position: no in-tree type or variable named `map` outside comments | none |
| Nesting | `map[u32]Part[..]` reads left to right (key, then value type) | `Part[..][u32]` reads right to left; harder |
| Risks | `T[..]` (owning handle) vs `T[]` (borrowed view) differ by two dots. Sema errors name both ("`i64[..]` is a growable list; pass `xs[..]` where `i64[]` is expected"). The expression `a[..]` still yields `T[]`, never `T[..]` | the same, plus `i64[i64]` looks like a typo to most readers |
| Semantics | §4 unchanged | §4 unchanged |

`T[*]` (C99's `[*]` for an unspecified size) is an alternative list suffix, but `*` already means GC pointer (`*T`). Listed in open question 1.

### Option B: named built-in constructors in the `fn(...)` style

```ember
global parts: Part[..256];            // bounded stays an array suffix (it is a value array)
global trail: list(Vec2);
global loot:  map(u32 -> Kind);       // a map is a function from keys to values

fn lowest(ps: Part[]) -> f32 { ... }  // views are unchanged
// body code identical to option A: push(trail, v), loot[17] = Kind::Gem, for (cell in loot), ...
let nested: map(u32 -> list(Part)) = [];
```

| Aspect | Detail |
|---|---|
| Reads as generics? | Partly. It mirrors ember's own built-in parameterized types, `fn(i64) -> i64` and `lambda fn(...)`: a closed set with parentheses and no angle brackets. But `list(T)` still looks like a type constructor, which is the GAP's caveat for `list<T>` (§8) |
| Parser | in parse_type, contextual keywords `list` and `map` when followed by `(`. Today `list(f32)` in type position is a parse error (`expected ';'`), so it is additive |
| Collisions | no type named `list` or `map`. The keywords are contextual, so variables named `list` or `map` stay legal |
| Nesting | the clearest of the four: `map(u32 -> list(Part))` |
| Risks | two new type keywords; the bounded list keeps a different shape (`Part[..256]`) from the growable one (`list(Part)`) |
| Semantics | §4 unchanged |

### Option C: typed handles over the extension natives (library-level, minimal compiler change)

```ember
let trail: array(Vec2) = array_new_of(Vec2, 0);   // the handle type carries the element type
array_push(trail, Vec2 { x: 1.0, y: 2.0 });       // sema checks v against Vec2
let p: Vec2 = array_get(trail, 0);
array_set(trail, 0, p);
let n = array_length(trail);                      // array(T) also widens to i64 for the old natives
let loot: map(u32, Kind) = map_new_of(u32, Kind);
map_put(loot, 17, Kind::Gem);
let k: Kind = map_at(loot, 17);
for (v in trail) { ... }                          // via the host-iterable hook, typed
```

| Dimension | Option C |
|---|---|
| Value vs handle | handle (i64 into `ext_array` / `ext_map`) |
| Ownership / lifetime | the existing process-wide stores; reclaimed only by `reset()`. Quotas, OOM and generations come from GA-SAFE-03 directly. No `delete` unless the extensions add `array_free` |
| Borrow as `T[]` | **none**. Natives cannot return slices on the interpreter (§2.5), and the bytes move on every push with no retirement. Copy-out only (`array_copy_to(xs, buf[..])`) |
| Iteration | the typed host-iterable hook; each element is a native call |
| Bounds checks | the new typed natives can trap (they run on the host side); the old ones stay silent for compatibility |
| Interop | the best of the four: `array(u8)` **is** today's u8 array, and widens to `i64` for every `array_*` native |
| Interpreter cost | a native call per element read or write: the same marshalling path as today's `array_get_*` (§2.5), which GA-PERF-05's rewrite does not remove |
| Console carts | **not available**: carts register no `ext_array` or `ext_map` (`console_device.cpp:1108-1111`) |
| Sema / lowering / backends | sema: a handle Type with an element (`Type::same`, `.em` flags, struct fields and globals all need it, or p05/p11 recur); compiler-known builtins `array_push`, `array_get` and so on, because a `NativeSig` cannot have a generic parameter, and struct-valued natives are not supported by the interpreter's dispatch or the console `shape_ok`. Lowering: native calls. Tree-walker: trivial |
| Maps | `ext_map`'s `unordered_map<int64,int64>` cannot hold struct values: it needs a new store anyway |
| Verdict | cheap to start, but it keeps today's per-call cost and mutex, gives no views and no carts, and still needs compiler-known builtins. It saves less than it looks |

### Option D: GC-owned containers on the `*T` tier

```ember
let trail = new Vec2[..]();          // spelling follows A or B; the object lives on the GC heap
push(trail, Vec2 { x: 1.0, y: 2.0 });
// no delete needed; `delete trail;` frees early, and a stale alias traps NullDeref (GcDerefCheck)
```

| Dimension | Option D |
|---|---|
| Value vs handle | reference (a `*T`-style GC pointer to a header) |
| Ownership / lifetime | traced by the precise frame and global root maps. Elements may hold `*T` once a stride RefMap exists (`gc.hpp` RefMap is per-object offsets today) |
| Borrow as `T[]` | **unsafe today**: views are not GC roots (§1.3, p16/p17). Needs that fix, plus the retirement rule of §4.3 for growth |
| Iteration / bounds | as §4.5 and §4.4 |
| Quotas | GC heap limits (`kMaxGcObjectBytes`, the RSS failsafe, which **aborts the process** past its limit; MEMORY_AND_GC §8 F101) rather than a recoverable per-context quota. Budget-metered collection |
| Interop | as §4.7 |
| Interpreter cost | like §4.9 for access (`GcDerefCheck` is already an op), plus collection pauses |
| Console carts | **not available**: `use_gc_env = false` and no `ext_gc`. Collection pauses also break the console's frame determinism |
| Sema / lowering / backends | reuses `*T` lowering in every backend. The tree-walker has `*T` support |
| Verdict | the easiest lifetime for users, but no carts, a known UAF to fix first, and a process abort instead of a trap at the limit. The good part is kept: the recommended core becomes GC-traced in phase 5 when the GC runtime is on |

---

## 6. Comparison

| | A1 | A2 | B | C | D |
|---|---|---|---|---|---|
| Avoids the generics reading | best | good | fair | good | as A or B |
| Consistent with `T[N]`, `T[]`, batch-3 `[..b]` | best | best | partial | none | as A or B |
| Inline element access (JIT and interpreter) | yes | yes | yes | no | yes |
| Borrow as `T[]` | yes (§4.3) | yes | yes | copy-out only | after the p16/p17 fix |
| Works in console carts | bounded: yes; lists and maps: after phase 2 wiring | same | same | no | no |
| Deterministic memory (no GC pauses) | yes | yes | yes | yes | no |
| Recoverable OOM trap | yes | yes | yes | yes (GA-SAFE-03) | no (RSS abort) |
| Implementation effort | L total (phased) | L | L | S–M | L, plus the UAF fix |
| Old natives unchanged | yes | yes | yes | yes (the typed handle widens to i64) | yes |

---

## 7. Recommendation

- **Semantics:** §4's core.
  - Bounded lists are inline values with no runtime.
  - Lists and maps are handles into a core, per-context store, with explicit `delete`, generation-checked handles, the GA-SAFE-03 quotas and OOM trap, frame-bound `T[]` views protected by buffer retirement, inline element access through one appended `HandleResolve` op, insertion-ordered maps that trap on a missing key, and GC tracing added later.
- **Spelling: A1** (`T[..N]`, `T[..]`, `map[K]V`).
  - It is the least template-like: an array suffix family plus Go's pre-generics map.
  - It matches `T[N]`, `T[]` and batch 3's `s[..b]`.
  - Every form is a parse error today, so it is purely additive.
  - B is the runner-up if the user prefers explicit words over `[..]`.
- **Ship bounded lists first.** They fix the cart pool pattern (mosskeep, homefire, cinder_run) with no runtime, no quota and no dependency on batch 2, and they validate the builtin names and view rules before any heap work.
- **Do not pursue C or D** as the primary design. C's per-call cost and missing views fail the efficiency goal; D cannot run in carts and depends on the open UAF.

---

## 8. What changes where (by phase)

| Area | Phase 1 (bounded) | Phase 2 (list) | Phase 3 (map) |
|---|---|---|---|
| `parser.cpp` | the `[..N]` suffix; a global with no initializer for a bounded type | `[..]`; `delete` on any expression | `map[K]V` |
| `ast.hpp` `Type` | a bounded flag plus `array_len` (or the synthesized struct name) | a list flag plus `elem` | a map flag, `elem` = V, a new `key` field |
| `sema.cpp` | the synthesized struct; builtins with shadowing; for-each kind; view class = `T[N]` view; by-value-parameter mutation warning | the POD rule; the frame-bound view class in `is_local_array_view`; place-based lazy allocation; escape checks; `delete` | key rules; `has`/`get`/`remove`; the missing-key trap; for-each kind |
| `thin_lower.cpp` | builtins over places (`resolve_place`) and the sub-slice; for-each | `HandleResolve`; header loads; the push fast path; slow-path natives; view-depth enter and leave | find and slot natives plus inline load and store |
| `thin_ir.hpp` and `thin_ir_ser` | none | one appended op `HandleResolve` (IDs stable) | none |
| `thin_emit.cpp`, `thin_emit_arm64.cpp` | none | `HandleResolve` inline; context fields | none |
| `thin_interp.cpp` | none | the `HandleResolve` case | none |
| `codegen.cpp` (Win64 tree-walker) | builtins over places, as in lowering | the resolve helper plus indirect load and store; natives | natives |
| `context.hpp` | none | appended slot-table base, size and view depth; `TrapReason` `StaleHandle` (if batch 2 does not add it) | `MissingKey`, `ConcurrentModification` (appended) |
| `src/containers.*` (new) | none | the store: slots, buffers, limbo, quotas, budget charges | the insertion-ordered hash table |
| `thin_effects`, passes | none | container natives as memory writers; bounds-elim proof rule | same |
| console runtime | Reset and migrate tests only | store reset on Reset, kept on hot swap; native-table wiring | same |
| `.em` codec | none (a struct by name) | reject in cross-module signatures | same; phase 4 adds flag bits |
| docs | TYPE_SYSTEM §16; guide types page; arrays page | MEMORY_AND_GC §1 (a new ownership category); SAFETY traps | TYPE_SYSTEM §14 successor |

**Effort calibration.** The last new `Type` kind, `*T` with `new` and `delete`, landed in wave commit `26cda0f` together with unrelated work: +923 lines in sema, +674 in thin_lower, +513 in codegen.cpp, +261 in the ARM64 emitter, +284 in thin_ir_ser, +13 in the interpreter. Containers are of similar breadth. Phase 1 is smaller because it reuses struct and array machinery.

---

## 9. Phased plan (paste-ready `TODO.md` entries)

- [ ] **Typed containers, phase 0: decisions and the GC-view safety fix** (GA-LANG-14; new item for §1.3; S; deps: none)
  - The user picks the spelling (A1, A2, B or C) and answers the open questions below. This note has landed as `docs/planning/plan_TYPED_CONTAINERS.md`; add its §1 probes as tests.
  - File and fix the GC-box view use-after-free (p16/p17: a `(*p)[..]` view outlives `p = null` / `delete p` + `gc_collect()`). Either keep the box rooted while a derived view is live in the frame, or reject views of GC-box contents. **Outcome: fixed by rejection in sema (`fix/gc-box-view-uaf`); p16/p17 are `sema_invalid_gc_view_*` fixtures.**
  - Fix `docs/guide/20-api/50-arrays.md:15`, which claims handles are reclaimed when unreachable.
  - **Verify:** p16 and p17 return 7 or trap, under ASan, with no passes and with the full `--passes` list, on x64, the interpreter and ARM64 QEMU.

- [ ] **Typed containers, phase 1: bounded lists `T[..N]`** (GA-LANG-14; M, about 1–2 weeks)
  - **Deps:** batch 3 (`len`, sub-slicing, and the import positions for the error tests). Nothing from batch 2.
  - **What:**
    - the synthesized `{ len: i64; items: T[N] }` representation;
    - the builtins `len`, `cap`, `push`, `pop`, `insert`, `remove`, `remove_swap`, `clear`, with user-definition shadowing;
    - `c[i]` through the batch-3 sub-slice;
    - `c[..]` and `c[a..b]` views under the existing `T[N]` escape rules;
    - `for (x in c)` with a per-iteration `len`;
    - globals with no initializer (empty), `= []` and `= [a, b]`;
    - the warning for mutating a by-value parameter;
    - the POD rule (§3.1).
  - **Verify:**
    - `tests/lang` positive fixtures (exit codes) and negative fixtures (`expect-error`) for every builtin and error. Each gives the same result with no passes and with the full `--passes` list, on the x64 JIT, the interpreter (`thin_interp_test` with `EMBER_LANG_FIXTURES`) and ARM64 QEMU, plus one copy inside a function with `match` or `defer` (Win64 tree-walker).
    - A console-runtime test: a cart-style pool global survives a hot swap and empties on Reset.
    - Every in-tree cart's frame hashes are unchanged.

- [ ] **Typed containers, phase 2: the container store and growable lists `T[..]`** (GA-LANG-14; L, several weeks)
  - **Deps:** phase 1; GA-SAFE-03 merged (the `HandleTable` handle format, quotas, `OutOfMemory`, a stale-handle trap), with the stable-slot and context-field requirements of §2.7.
  - **What:**
    - the core `src/containers.{hpp,cpp}`: per-context slots, the header, the doubling buffer, the limbo list and view depth (§4.3), quota and budget charging;
    - the appended `HandleResolve` op in the x64 and ARM64 emitters and the interpreter, plus the helper in the tree-walker;
    - sema: the type, the POD rule, the frame-bound view class, place-based lazy allocation, `delete`, the owner check;
    - lowering: fast paths, slow-path natives, the `thin_effects` classification;
    - console wiring: the store resets on Reset and is kept on a hot swap;
    - `.em`: reject container types in cross-module signatures.
  - **Verify:**
    - fixtures for indexing, push and pop, views, sub-slices, nested lists, list fields in structs and globals, for-each with a push in the body, stale-handle and `delete`-alias traps, and an `OutOfMemory` trap under a small quota;
    - a view-after-growth fixture that is ASan-clean;
    - the full no-passes / `--passes`, x64 / interpreter / ARM64 QEMU / Win64 tree-walker matrix;
    - an interpreter measurement gate (§4.9): slice read vs inline `HandleResolve` list read vs native-resolve list read vs `array_get_i64`, on desktop and, if possible, the Cortex-A35; the interpreter lowering is chosen from these numbers and the numbers are recorded in the plan;
    - a 1M-iteration push/`delete` churn soak with flat RSS.

- [ ] **Typed containers, phase 3: typed maps `map[K]V` with integer, enum and bool keys** (GA-LANG-14; M–L)
  - **Deps:** phase 2.
  - **What:**
    - an insertion-ordered compact hash table in the store;
    - `m[k]` read (traps `MissingKey`) and write (inserts);
    - `has`, `get`, `remove`, `clear`, `len`, `clone`, `reserve`;
    - `m[k].field += 1` places;
    - `for (k in m)` in insertion order, trapping on a structural change.
  - **Verify:**
    - fixtures for each operation and trap;
    - an iteration-order determinism fixture, identical on x64, the interpreter and ARM64;
    - a 1e6-insert soak under quota;
    - the same pass and backend matrix as phase 2.

- [ ] **Typed containers, phase 4: interop, docs and tooling** (GA-LANG-14, GA-DOCS-04/05; S–M)
  - **Deps:** phase 3.
  - **What:**
    - an optional copying bridge from an `array<u8>` handle to `u8[..]`;
    - `keys(m)` and `values(m)`;
    - `.em` type flag bits for container types, with a format-version bump;
    - TYPE_SYSTEM §16, a MEMORY_AND_GC ownership category, SAFETY trap reasons;
    - a rewrite of the guide's arrays page around the typed kinds, plus a migration guide from `array_*`;
    - an IDE docs bundle regeneration;
    - optionally, port `self_hosted/lex.ember`'s token store to `Token[..]` as the showcase.
  - **Verify:** doc-tested guide examples run in CI; the `.em` round-trip test covers container signatures; `ember_check` and the IDE agree.

- [ ] **Typed containers, phase 5: automatic reclamation and string keys** (GA-LANG-14 with GA-RT-01; L)
  - **Deps:** GA-RT-01 (handle reclamation); the phase 0 view fix.
  - **What:**
    - when the GC runtime is on, list and map slots appear in the precise frame and global root maps, the store reports nested handles and `*T` elements precisely (a stride RefMap), and unreachable containers are reclaimed; `delete` stays valid;
    - `*T` and, if wanted, lambda elements;
    - `map[string]V` as a content-keyed map (key bytes copied in); lookups by `u8[]` do not allocate.
  - **Verify:** a flat-RSS soak over 1M ticks with container churn on the CLI `--tick` and in the web IDE; GC-collect fixtures for nested containers; string-key fixtures on every backend.

---

## 10. Open questions for the user

1. **Spelling:** **answered 2026-12-17: A1.**
   - A1: `T[..N]`, `T[..]`, `map[K]V` (recommended, chosen);
   - A2: maps as `V[K]`;
   - B: `list(T)` and `map(K -> V)`;
   - C: library typed handles.

   Separately: should lists be `T[*]` instead of `T[..]`?
2. **A full bounded list on `push`:** trap `BoundsCheck` (recommended; test with `len(c) < cap(c)` first), or return a `bool`, or add a `try_push`?
3. **A missing map key on read:** trap with a new `MissingKey` reason (recommended), Go-style zero value, or reuse `BoundsCheck`?
4. **Map iteration order:** insertion order (recommended), or ascending keys like today's `map_key_at` (a sort after each change)?
5. **Lifetime model:** explicit `delete` with generation traps now and GC tracing later (recommended), or GC-only from the start (option D: no carts, and it needs the UAF fix first)?
6. **Null and lazy allocation:** a null list or map reads as empty, and the first mutating builtin allocates it and writes the handle back. Globals and fields must work this way for console Reset to stay a `memcpy`. Should locals initialized with `[]` allocate eagerly (recommended), or also lazily?
7. **Carts:** wire lists and maps into the console runtime in phase 2 (recommended), or keep carts to bounded lists only?
8. **Bounded capacity sizes:** today `T[N]` accepts only integer literals. Should `T[..MAX_PARTS]` with a named `const` be part of phase 1, and `T[N]` gain it too?
9. **Deep `const` (batch 2):** does `const xs: T[..] = ...` forbid `push` and element writes through that binding, given that aliases can still mutate?
10. **Cross-context use:** trap a list or map handle used by a different context (recommended), or document it as a race, like shared globals?
11. **Iteration and views:**
    - Is a structural change during map iteration acceptable as a trap?
    - May list views be held across `yield` in coroutines (buffers are retired until the coroutine finishes)?
12. **Keys:**
    - struct keys made only of integer and enum fields, in phase 3?
    - content-copied `u8[]` keys before GA-RT-01, so carts, which have no `string`, get text keys?
13. **By-value bounded-list parameters:** warn when a function mutates one (recommended), or reject the mutation?
14. **Bridges:** is a copying `array<u8>` ⇄ `u8[..]` bridge wanted, or should the old and new worlds stay fully separate?
15. **The GC-box view UAF (§1.3):** file it as a new P0 safety item ahead of this work?

---

## Appendix: probe files

In `/tmp/claude-1000/s/266555428560/scratchpad/b3/design/probes/`. Run with a copy of the b3 `ember_cli` at `fd49e36`, which is in `../bin/`.

- p01–p11, p14: today's limits (§1.1).
- p12: a GC-box view within a frame (returns 42).
- p13: a GC-box view cannot be returned (sema error).
- p15: a hand-written local pool with swap-remove.
- p16, p17: the GC view UAF (both return 99, also with `--passes`).
- p18: an empty array literal is rejected.
- p19: `sizeof` returns `u64`.
- p20: method-call sugar on natives works (returns 26).
- s1–s7: every candidate type spelling is a parse error today.
- b01, b02: the x64 handle vs slice read benchmark.

---

## Review (2026-12-17, language-design review against `fd49e36`)

Evidence tags: **[probe]** = run with `design/bin/ember_cli`, with no passes and with the full `--passes` list (review probes are in `/tmp/claude-1000/s/266555428560/scratchpad/b3/rev.*/`); **[source]** = read in the b3 worktree; **[reasoning]** = not executed, follows from the design text.

### R0. Verdict

- **Accept the direction: A1 spelling over the §4 core, bounded lists first.** Nothing found overturns it.
- **Bounded lists (phase 1) are sound** once the six corrections in R2 are applied. They are the part to build next.
- **Lists and maps (phases 2–3) are not yet sound as written.** The view-retirement scheme, lazy allocation, the foreign-handle check and three lowering rules have holes (R3). All are fixable inside the same design; none needs a different option. Phase 2 must not start until R3's items are settled in the note.
- **No option introduces user generics.** Option C is the closest to reading like them (R1).

### R1. Verdict per option

| Option | Verdict | Why |
|---|---|---|
| **A1** `T[..N]`, `T[..]`, `map[K]V` | **Accept (preferred)** | Closed compiler-known set, no type parameters a user can declare. s1–s3 and s7 are parse errors today ("expected integer array size") **[probe]**, so it is additive. The `T[..]` / `T[]` two-dot difference is the real cost; it needs the sema hints in §5 plus one more rule (R4.1). |
| **A2** maps as `V[K]` | **Reject** | Same semantics, worse reading, and it closes off `T[CONST]` array sizes (open question 8), which carts want more than they want this spelling. |
| **B** `list(T)`, `map(K -> V)` | **Acceptable runner-up** | Sound and additive (s5, s6 are parse errors **[probe]**). It reads as a type constructor, which is the non-goal's concern, and it splits the bounded and growable spellings. Choose it only if the user finds `[..]` vs `[]` too easy to confuse. |
| **C** typed handles over natives | **Reject** | Blockers confirmed: carts register only `ext_math` plus console natives (`console_device.cpp:1108-1111`) **[source]**; the interpreter's native slice return is a stub (`thin_interp.cpp:1670-1676`) **[source]**. Correction to §6: `array_new_of(Vec2, 0)` passes a **type as a call argument**, the most template-like form in the note. Its "avoids the generics reading" rating should be "fair", not "good". |
| **D** GC-owned | **Reject as primary** | `use_gc_env = false` on the console (`console_runtime.cpp:260`) **[source]**; p16 and p17 both return 99 with and without passes **[probe]**. |

### R2. Bounded lists: corrections

1. **§3.2 is wrong about `T[N]` parameters.** Fixed arrays cannot be passed or returned by value at all: `fn f(a: i64[4])` called with an array gives "cannot pass a fixed array i64[4] by value" **[probe v2]**. A struct holding an array can be passed and returned (**[probe u5]**, exit 53). So a bounded list built as a synthesized struct would be passable where its sibling `T[N]` is not, and each call would silently copy all `N` slots. **Recommendation:** phase 1 rejects bounded lists as parameters and returns, with the same message as `T[N]` ("pass `c[..]`"). That removes open question 13 and the by-value mutation warning. Lifting it later is additive.
2. **`f(c[i])` with a struct element is a sema error today**: "a struct-by-value argument must be a plain local variable, a struct literal, or a call" **[probe v3]**. §5's example is not affected, but the guide must show `let p = c[i]; f(p);`, or phase 1 must add the copy-to-temporary. This restriction is also what keeps interior pointers out of calls (R3.3); keep the copy if it is relaxed.
3. **for-each over a fixed array is rejected today** ("for-each iterable must be a slice, array handle, or map/host collection handle (got i64[4])") **[probe u4]**. For-each over a bounded list is therefore new work in lowering and in the tree-walker, not a reuse. Make §4.8's aside the plan: desugar container for-each to an index loop in sema, so one implementation serves every backend. Decide whether `for (x in a)` on plain `T[N]` lands at the same time.
4. **§4.1 and §4.9 disagree on the check count.** §4.1 lowers `c[i]` as a sub-slice check (`len <= N`) plus a slice check (`i < len`); §4.9 says "one bounds check". One check (`i <u len`) is sound only if `len <= N` is an invariant. State the invariant and what protects it: `.len` is read-only, `items` cannot be named by user code, and storage is zero-initialized. Otherwise keep both checks and correct §4.9.
5. **"Zero value = empty" holds for locals too, but nothing pins it.** `let mut b: B;` reads as zero, including when re-entered in a loop body after being dirtied **[probe v1, u6]**. No fixture or doc guarantees it. Phase 1 must add that fixture on every backend, because an uninitialized `len` would expose stale stack contents.
6. **A bounded list inside a GC box widens p16.** `(*p).pool[..]` is the same unrooted view. Phase 1 rejects views of bounded lists reached through `*T` (R2.6); the phase 0 fix has since landed and generalized that rule to fixed arrays.

Also: `= [a, b]` for a global needs new work, since a struct literal holding an array literal is rejected in a global initializer today ("a fixed-array array literal may only appear as a `let`/`const` initializer") **[probe u3]**. The no-initializer form is unaffected.

### R3. Lists and maps: soundness corrections (must be fixed in the note before phase 2)

1. **View depth and limbo are per-context, but stacks are not.** **[source + reasoning]**
   - Coroutines are fibers with their own `mmap`ed stacks (`ext_coroutine.cpp:26,52-68`); a suspended coroutine's frames stay live while other code runs. `thread_spawn` workers share the context and have their own trap recovery (`ext_thread.cpp:300-365`).
   - "Cleared on trap or host return" then frees limbo buffers that a suspended coroutine or a joiner parked in `thread_join` still views. That is a use-after-free. Example: the parent holds `v = xs[..]` and joins; the worker pushes (buffer retired), then traps; depth is cleared and limbo freed; the parent reads `v`.
   - **Fix:** restore view depth to a snapshot taken at each recovery point (as `catch_saved_call_depths` does for call depth, `context.hpp:186-199`), never clear it to 0; and **reject a list view that is live across `yield`** in sema. Open question 11's "may views be held across yield" is not a free choice under this scheme: the answer is no.
2. **Limbo can grow without bound in a long-running frame.** A `main` loop that never returns keeps depth above 0, so a create / view / `delete` cycle in its body retires every buffer until the quota traps `OutOfMemory`. The "simpler fallback" (retire until the outermost call returns) makes this the normal case for `ember run` game loops. **[reasoning]** Keep the counter, and add a per-loop-iteration or per-statement flush rule, or document the limit and test it.
3. **Interior pointers that are not `T[]` views are not covered by the `viewed` flag.** **[reasoning]** The note covers `xs[i].f op= rhs`. It must also name:
   - `xs[i] = make()` when the struct return uses a hidden result pointer: the result must go to a temporary, not into the buffer;
   - `push(xs, xs[0])` and `insert(xs, i, xs[j])`: the source element address must not be held across the grow native;
   - `m[a] = m[b]`: an inserting write may rehash, so the read must complete first;
   - `m[k].f += g()` for maps, the same rule as lists.
4. **`HandleResolve` must not be merged or hoisted across any call.** **[reasoning; precedent in source]** GVN or LICM reusing a resolved header across a call that runs `delete` plus slot reuse skips the generation check, and the statically known element size is then applied to a different container. `GcDerefCheck` is already excluded from the pure and removable sets (`thin_effects.cpp:135,490`); `HandleResolve` needs the same classification **and** every call (script, indirect, native) must invalidate both the resolve result and the header loads. §4.8 only lists the container natives as writers. That is not enough: any script call can push.
5. **The foreign-context check does not work as described.** **[reasoning]** The store is per-context and resolved through `ctx`, so a foreign handle indexes *this* context's table and finds a local header whose owner id is this context. With equal index and generation it resolves to an unrelated container, possibly of another element size, which is an out-of-bounds access. **Fix:** put a context tag in the handle, or draw generations from a process-wide counter. In addition, store an element-type id in the header and compare it in `HandleResolve` (one compare). This also protects hot-swap migration and any future forged-handle path.
6. **Lazy allocation loses data through a parameter.** **[reasoning]** `fn add(l: Vec2[..]) { push(l, v); }` called with a still-null global allocates into the local `l`; the global stays empty and the new list leaks. This is the ordinary "helper that appends" case, not the rare alias §4.2 describes. Options, for the user (extends open question 6):
   - (a) materialize on escape: reading a null list or map from a global or field place as a value (argument, assignment, return) allocates and writes back first; reads consumed by a read-only builtin stay null. Recommended.
   - (b) allocate global containers in module start. `runtime_reset` already calls `start_module(true)` after the `memcpy` (`console_runtime.cpp:687-689`) **[source]**, so Reset could re-create them; list fields inside structs still need (a).
   - (c) trap `NullDeref` on a mutating builtin through a null parameter or local, as Go does for a nil map.
7. **Taking a view of a null list writes `viewed` into the shared static empty header.** **[reasoning]** Special-case it: a view of null is `{ptr: 0, len: 0}` with no flag write.
8. **§2.7 (d) and (e) contradict each other.** A chunked slot table has no single base to publish in two `context_t` fields. Choose a contiguous table sized by the handle quota. On WASM and the Pocket there is no lazy reservation, so the table's full size is committed up front: state the per-host quota and bytes.
9. **Carts never get automatic reclamation.** Phase 5 depends on the GC runtime, which the console does not have. In carts, `delete` is permanent, and `delete outer` does not free nested lists, so nested containers leak until Reset. **[reasoning]** Decide now: either `delete` frees nested containers it can reach by type (safe, because stale aliases trap), or carts get bounded lists plus flat lists and maps only. Hot swap needs a typed sweep that frees containers no longer reachable from kept globals, and `plain_type` / `plain_struct` (`console_runtime.cpp:366-392`) must learn list fields **[source]**.
10. **Map hashing must be deterministic and bounded.** **[reasoning]** A fixed hash over integer keys keeps insertion order identical across backends, but lets a script build long probe chains inside a native that the budget does not meter. Charge the budget per probe or per rehash step, and charge before mutating so a `BudgetExceeded` trap cannot leave a half-rehashed table.

### R4. Spelling and builtin names

1. **`T[..]` vs `T[]`.** Add a rule that a `T[..]` argument where `T[]` is expected is an error with the fix in the message ("pass `xs[..]`"), never an implicit borrow: an implicit borrow would hide the view-retirement cost and the frame-bound restriction.
2. **Builtin name inventory is incomplete.** **[probe: grep over in-tree `.ember`]** `fn get` is defined in 2 files (the note does not list it); `cap` is a variable name in 13 files and `values` in 2; `fn pop` in 1; `fn clear` once inside a namespace. Shadowing must cover locals as well as functions, as E2 requires for `len`.
3. **Prefer type-directed builtins over whole-program shadowing.** **[reasoning]** Imports inline text into one namespace, so one imported library that defines `fn remove(...)` would disable `remove` on every list in the program. Since no existing user function can accept a container type, the rule "the builtin applies when argument 1 is a container; otherwise the user's function applies" is fully backward compatible and avoids that. Batch 3's `len` on slices stays as decided (E2).

### R5. Cost, quotas and console impact

- **"Inline element access on every backend" is overstated.** The tree-walker uses a helper call, and the interpreter lowering is undecided until the phase 2 measurement. The interpreter's `CallNative` path is as §2.5 describes (name lookup at `thin_interp.cpp:1614`, a heap `std::vector` per call at `:1624`) **[source]**. Say "inline on the x64 and ARM64 JITs".
- **`HandleResolve` at "6–8 instructions" is optimistic** once the null mapping, the index bound, the generation compare and the type or owner compare are all present. Budget for about 10–12 and measure.
- **Quotas:** correct as designed, provided limbo bytes are counted (they are) and R3.2 is addressed. Bounded lists are limited only by the frame budget and the 1 MiB globals block.
- **Console:** Reset and hot-swap behaviour for bounded lists follows from `migrate()` as claimed (type string, size, array lengths and fingerprint compared at `console_runtime.cpp:455-482`) **[source]**. No savestate, rewind or rollback code exists in `console/core`, so heap containers break no snapshot feature today; note that they would constrain one later.
- **Compatibility with existing natives:** sound. Keeping `array_*` / `map_*` separate with no implicit conversion is the right call.

### R6. Phasing

- **Phase 0 is not "S".** (Outcome: the rejection route was taken and needed no backend work.) Rooting a view's box needs frame-map work on three backends; rejecting views of box contents breaks p12, which works today. Split it: decisions and the docs fix (S), and the GC-view fix as its own P0 safety item (M). Phase 1 does not depend on the fix if R2.6 is applied.
- **Phase 1 "M, 1–2 weeks" is plausible** with R2.1 and R2.3 applied (no parameter passing, for-each desugared in sema).
- **Phase 2 should assume its own per-context table as the baseline,** not a fallback, and hand requirements (d) and (e) to the batch-2 owners now while GA-SAFE-03 is still being built. Its "L" estimate should grow by the R3 items: view accounting across coroutines and workers, the type id, the hot-swap sweep.
- **Phase 5 does not reach carts** (R3.9). State that in §9.

### R7. Corrections to queue (todos)

- [ ] §3.2: replace "pass by hidden pointer, as for `T[N]`" with "not passable in phase 1, like `T[N]`"; drop open question 13.
- [ ] §4.1 / §4.9: state the `len <= N` invariant and its protections, or keep two checks and fix the cost claim.
- [ ] §4.1: note that `= [a, b]` on a global is new initializer work; add a zero-init fixture requirement for locals.
- [ ] §4.1 / phase 1: reject views of a bounded list reached through `*T` until the p16/p17 fix.
- [ ] §4.5 / §4.8: make "desugar container for-each in sema" the plan; record that for-each over `T[N]` is rejected today.
- [ ] §4.3: replace "cleared on trap or host return" with snapshot-and-restore; reject list views live across `yield`; add the worker-trap and coroutine cases to the phase 2 fixtures (ASan).
- [ ] §4.3: bound limbo in a frame that never returns, or document and test the `OutOfMemory` outcome.
- [ ] §4.3: list the four interior-pointer cases of R3.3 as lowering rules with fixtures.
- [ ] §4.8: every call invalidates `HandleResolve` results and header loads; classify the op like `GcDerefCheck`.
- [ ] §4.2: fix the foreign-handle check (context tag or process-wide generations) and add an element-type id to the header.
- [ ] §4.2 / open question 6: replace the lazy-allocation rule with one of R3.6 (a)–(c); add the "append through a parameter" case to the open questions.
- [ ] §4.2: a view of a null list must not write the static header.
- [ ] §2.7: resolve (d) vs (e); give the committed table size per host.
- [ ] §4.2 / §9: decide nested-container freeing on `delete` and the hot-swap sweep; state that carts never get phase 5.
- [ ] §4.5: meter map probes and rehash under the budget, charging before mutation.
- [ ] §3.3: add `get`, `cap`, `values` to the collision inventory; adopt type-directed builtins.
- [ ] §5 / §6: rate option C "fair" on the generics reading; change "inline element access on every backend" to "on the JITs".
- [ ] §9: split phase 0; make the per-context table the phase 2 baseline and send (d)/(e) to batch 2.

---

## Phase 1 status (2026-12)

**Shipped** (branch `feat/typed-containers-phase1`, commits `lang: zero-default globals ...` through `lang: for-each over bounded lists and fixed arrays`, plus console test and docs):

- zero-default globals of every type and `[v; N]` repeat literals (GA-LANG-16 item 0);
- the bounded list `T[..N]` as a parser-synthesized packed struct `{len: i64; items: T[N]}`: declarations, `[]`/`[a, b]`/`[v; K]` initializers (locals, globals, nested in global struct literals), `c[i]`, views `c[..]`/`c[a..b]`, `len`/`cap` in three spellings, `push`/`pop`/`insert`/`remove`/`remove_swap`/`clear` (function and method spelling, type-directed), for-each over lists and fixed arrays;
- deep-const interaction: every mutating builtin and element store on a `const` list is a compile error; views of one are const views;
- console: hot swap keeps a list only when type and element layout are unchanged (`console_headless_test` pool block), Reset restores the baked initializer;
- `T[..]` and `map[K]V` give a clear "planned" error; no new ThinOp, TrapReason or context field.

**Deviations from the design:**

- two checks per element access, not one (§4.1/§4.9 corrected above);
- `remove` and `remove_swap` return nothing (the design had them return the element);
- `return pop(c)` and `f(c[i])` with a struct element are rejected like `return a[i]`: assign to a local first;
- no repeat literals for slice targets; no array literals in the fields of a *local* struct literal; a local repeat literal cannot hold fn handles or lambdas;
- const lists are not folded into other global initializers (`L.len`, `L[i]` in a global initializer warns and starts at zero);
- builtins accept only a variable path as argument 1, and `push`/`insert`/`remove`/`remove_swap`/`clear` are statements (not usable in `defer` or as values);
- `static_assert(sizeof(...) == N)` is not accepted on this base (pre-existing), so `sizeof` is pinned by a run-time return value.

**D9 (named-const capacities, `T[..N]` with a `const N`):** done in step 7. The parser records every integer `const` global in declaration order and
resolves `T[NAME]`, `T[..NAME]` and `[v; NAME]` to the number at the point of use (a small integer
evaluator over literals, unary minus, binary arithmetic, shifts, bit and/or, integer casts and earlier
consts). Forward references, non-const globals, non-integer consts and cycles report "must name an
integer const declared earlier"; zero or negative values report "zero or negative". The AST and the
list struct name are identical to the literal spelling, so no sema or backend change. `map[CAP]`
with an integer const is an array of map handles, as `map[4]` is. Fixtures: `valid_const_capacity`,
`valid_const_capacity_ns`, `valid_const_repeat_count`, `invalid_const_capacity_*`.

**Follow-ups:**

- add the fixture for `push` on a const list once deep const lands everywhere (done on this base: `sema_invalid_blist_const_push` and friends; keep them when deep const changes);
- validate list `len` words in `em_loader` (an `.em` image can forge `len`; the two checks keep it memory-safe, a loader check would reject the image early);
- extend the GC-view rule to fixed arrays inside GC objects;
- ARM64 JIT coverage of the new fixtures is macOS CI only (Linux aarch64 is not a JIT host here);
- a `static_assert` over `sizeof` (pre-existing limit; named-const sizes themselves are done, D9).
