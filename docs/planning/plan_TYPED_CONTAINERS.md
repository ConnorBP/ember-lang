# Typed built-in containers (GA-LANG-14): design note

- **Status:** phase 1 (bounded lists `T[..N]`, zero-default globals, `[v; N]`) is merged (PR #41). **Phases 2 and 3 (growable lists `T[..]`, maps `map[K]V`) are designed and settled in §4.2 to §4.14 (2026-12-24)**, with the files in §8 and the order of commits and tests in §9; branch `feat/growable-lists-maps`. Spelling: A1, chosen by the user 2026-12-17.
- **Where the settled design differs from the answers recommended on 2026-12-17:** no `delete` and no handles (question 5), `=` copies instead of making a second name for one list (§3.2), no null lists (question 6), no lists inside lists (§3.1), no trap when a map changes while it is walked (question 11), no new trap reasons (question 3). The reasons are in §4.2.1 and §4.11 to §4.13.
- **Date / base:** 2026-12-17, written against `fd49e36`. Branch `feat/lang-ergonomics-batch-3` has since added `len(x)`/`.len` and `s[a..b]` sub-slicing (GA-LANG-04) and namespaced types (GA-LANG-03); every container design below should reuse them: a typed list borrowed as `T[]` gets `.len`, sub-slicing and the slice escape rules for free.
- **Where it belongs:** `docs/planning/plan_TYPED_CONTAINERS.md`; the queued item is GA-LANG-14 in `docs/ROADMAP.md` section C.
- **Motivation:** the user asked (2026-12-17) to "improve maps and arrays", and then chose spelling A1. The templates non-goal (`docs/ROADMAP.md`, hard non-goals) still stands: user-defined generics stay out of scope, and A1 adds only a closed set of compiler-known container types.
- **Probes** (scratch files, not committed; re-create from the quoted snippets): every program cited in §1 was run with the b3 build of `ember_cli` at `fd49e36` (x64 Linux JIT). The probes of 2026-12-24 are described in §4.14.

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
| **List** | growable, any plain-data element | a **place** in the globals block that holds a `T[]` pair; blocks in the module's `ListStore` | yes: `src/list_store.cpp`, seven natives |
| **Map** | integer, bool or enum keys to any plain-data value | the same, with two pairs (keys, values) | yes, same store, four natives |

**Two decisions, kept separate on purpose:**

1. **Storage and lifetime (semantics).** The recommendation is §4's core:
   - bounded lists are inline values;
   - lists and maps are fixed places of the program; their memory lives as long as the module, so there is no `delete`, no stale handle and no garbage collector.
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
- Lists and maps (phases 2–3) need GA-SAFE-03's quota and OOM trap (merged).
- String elements and string keys need GA-RT-01.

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

(Written 2026-12-17. What has changed in the code since is listed in §4.2.1.)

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
| opaque handles (`string`, `vec3`, ...) | **no** (as built in phase 1): nothing frees them (GA-RT-01) | no | 5 |
| `fn(...)` handles | **no** (as built in phase 1) | no | later |
| bounded lists `T[..N]` | yes (inline value) | no | 1–3 |
| growable lists and maps (nesting) | **no** (§4.12): use `Part[..][16]` or `Part[..8]` | no | — |
| slices `T[]` | **no**: a stored view could outlive its frame. This matches the existing rule "cannot store a stack-derived slice into heap-allocated ..." | no | — |
| lambdas | **no** (the env pointer is frame or GC memory) | no | revisit in phase 5 |
| `*T` GC references | **no** until the store is GC-traced | no | 5 |

### 3.2 Copy and assignment

- **Bounded list `T[..N]`:** a value, exactly like `T[N]`.
  - **Phase 1 (R7 correction):** a bounded list is **not passable or returnable by value**, exactly like `T[N]` ("pass `c[..]`"); open question 13 is gone. Assignment between lists of one type copies the length and all `N` slots. A struct that contains a list is an ordinary struct: it is passable and returnable, and the copy includes `len` and all `N` slots.
  - The idiom for "a helper that appends" is a global, or a view-taking fn that writes elements.
- **List and map (settled 2026-12-24, §4.3):** a value too: `ys = xs;` copies the elements. A parameter `l: T[..]` is a reference to the caller's list. Lists are not returned, and a struct that holds one is not copied.
- **`const`:** a `const` bounded list is a constant value, so no mutating builtin applies to it. A `const` growable list or map is refused (`a const list would stay empty for ever`).

### 3.3 Builtins

These are free functions. Method-call sugar gives `xs.push(v)` automatically. A user definition with the same name shadows the builtin, with the same rule batch 3 uses for `len`. **Phase 1 (R7 correction): builtins are type-directed**: they apply only when argument 1 is a bounded list, so a user `fn push(a: i64, ...)` keeps working. The collision inventory is: `cap` as a variable name in carts (a local or global named `cap` still resolves to the variable), `values`, and user fns named `get`, `pop`, `clear`, `len` (including namespaced ones such as `ns::clear`, and fn-handle fields called `s.push(1)`); fixtures `valid_blist_user_fn_collisions`, `valid_blist_handle_field_collisions`, `valid_blist_len_user_fn` and `valid_blist_user_cap_fn` pin them. In-tree, `fn pop` appears once (`console/tests/fixtures/docs_insert/hard3.ember:6`) and `fn clear` once, inside a namespace; `push`, `insert`, `remove`, `has` and `reserve` have no definitions.

The operations of lists and maps, with their traps and cost, are in §4.8; those of bounded lists in `docs/spec/TYPE_SYSTEM.md` §16.3.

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

### 4.2 Lists and maps: the settled design (2026-12-24)

This section replaces the first version of §4.2 to §4.9 (handles into a per-context store, `delete`, view
retirement, a `HandleResolve` op). Every statement was checked against the code at `1a9b4392`; what was tried is in
§4.14. The spelling (A1) is unchanged.

**The design in seven sentences.**

1. A list or map is a **place in the program, not a value that moves**: a global, a field of a global struct, an element
   of a global array, or a local declaration.
2. Every place lives in the module's **globals block**; a local list is a hidden global that its declaration empties.
3. The place holds a plain `T[]` pair `{ptr, len}` (a map holds two, keys and values), so reading an element is the slice
   access every back end already has.
4. The memory behind it belongs to a **`ListStore` owned by the module**, next to its globals block. A block is freed only
   when the module goes, so no address a script can hold ever points to freed memory.
5. A parameter of type `T[..]` is a **reference** to the caller's place; `=` **copies** the elements.
6. Growing, shrinking and hashing are eleven natives, `(u8[] place) -> i64` or `(u8[] place, i64) -> i64`, two shapes the
   hosts have today. They find the list by the **address of its place** and refuse every other address.
7. Sema rewrites every operation into AST that phase 1 already uses. **No new ThinOp, TrapReason, context field, or line
   in `thin_lower.cpp`, `thin_interp.cpp`, `codegen.cpp` or an emitter.**

#### 4.2.1 Statements of the first version that do not hold in today's code

| First version | Today |
|---|---|
| "The store is per-context" (§4.2) | The console makes a **new `context_t` and a new `StoreQuota` for every call** (`run_slot`, `console_runtime.cpp`): such a store would lose every list at the end of each tick. The globals block is what lives from tick to tick |
| Two fields in the `context_t` prefix (§2.7 e) | The prefix is pinned by `static_assert`s (`stack_limit` at 56) and shared by hand-written stubs, two JITs and the wasm emitter. Possible, but not free |
| "Batch 2 delivers a stale-handle trap" (§2.7 a) | `HandleTable` exists; a stale handle returns 0 or does nothing. There is no trap reason for it |
| Four back ends | Five: the WebAssembly emitter came later. It passes slices and struct places in its imported-memory form (the carts) and refuses them in its self-contained form (filters, `emit-wasm`) |
| "The interpreter needs a measurement gate" (§4.8) | Not needed: a list read is the same instructions on every back end |
| "Open question 11: views across `yield`" | Coroutines take one `i64`, so no view or reference can enter one from outside; inside one, blocks live as long as the module |
| "C5 is an open hole" (`MEMORY_AND_GC.md` §3) | Closed since: `compute_borrow_retain` tracks borrowed and retained slice parameters. The spec text is out of date |
| The collector's frame maps and parked chains must learn about lists (§5 D, §9 phase 5) | Not needed: no frame holds a list and no element holds a pointer, so the collector never looks at one |
| for-each | `for (i in 0..len(xs))` exists now. Its end is worked out **once**, before the loop; `for (x in xs)` re-reads the length every round |
| Struct fields have no defaults | They have (`hp: i64 = 5;`); a list field cannot have one, it starts empty |
| "Reset is a `memcpy`" and `plain_type` rejects handles | Still true (`runtime_reset`, `migrate`) |
| Natives returning `T[]` | Still not possible on the interpreter and refused by the console's `shape_ok` |

#### 4.2.2 Representation

The parser synthesizes the types, as it does for `T[..N]` (names contain `[` or `$` and cannot be written by a user):

```
Vec2[..]        = struct { s: Core[1] }      Core = struct { v: Vec2[] }            16 bytes
map[u32]Kind    = struct { s: Core[1] }      Core = struct { k: u32[]; v: Kind[] }  32 bytes
```

- The one-element array is there so that `P.s[..]`, an ordinary view, is the **address of the place**. That is what the
  natives get, and what a parameter of type `T[..]` holds (its internal type is `Core[]`, one element long).
- All-zero bytes are the empty list and the empty map, as in phase 1. A slice inside a global aggregate is stored as an
  absolute address today (rule K2 in `globals.hpp`), 64 bits wide on every target, so nothing is rebased.
- The script never writes the pair. Natives write it, and it is only ever copied by the hot swap of the console.
- `is_bounded_name` (`typed_containers.hpp`, used by sema and `globals.hpp`) accepts any name with `[..` that ends in `]`:
  it must ask for digits between `[..` and `]`, or `Vec2[..]` is taken for a bounded list.

#### 4.2.3 What each construct becomes

`P` is the place (a pure path, index expressions frozen first as in phase 1); `C` is `P.s[0]` for a place and `l[0]` for a
parameter `l`; `R` is `P.s[..]` or `l`; `t` is a hidden `i64` local.

| Source | Rewritten to |
|---|---|
| `xs[i]`, read, write, `.f`, `op=` | `C.v[i]` |
| `xs[f()]` (an index with a call or an assignment) | `P.s[(t = f()) - t].v[t]`: the index first, then the list is looked up |
| `len(xs)`, `xs.len` | `C.v.len`; a map: `C.k.len` |
| `xs[..]`, `xs[a..b]` | `C.v`, `C.v[a..b]`, marked as a frame view |
| `push(xs, v)` | `{ let v1 = v; let n1 = list_push(R); C.v[n1] = v1; }` |
| `insert(xs, i, v)` | the same with `list_insert(R, i)` |
| `pop(xs)` | `C.v[list_pop(R)]` (the pair is read before the length drops: phase 1's form) |
| `remove`, `remove_swap`, `clear`, `reserve` | `P.s[list_...(R, i)];` (for a parameter `l[...]`) as a statement: the native returns 0 or -1, and as an index into one element -1 traps at once |
| `m[k]` read, `m[k].f = v`, `m[k] op= v` | `C.v[map_at(R, k)]`: the key must be there (a `k` with a call: the `t` form, as for `xs[f()]`) |
| `m[k] = v` | `P.s[(t = map_put(R, k)) - t].v[t] = v`: inserts when the key is new |
| `has(m, k)` | `map_find(R, k) >= 0` |
| `get(m, k, d)` | `(t = map_find(R, k)) >= 0 ? C.v[t] : d` |
| `for (x in xs)`, `for (k in m)` | phase 1's index loop over `C.v` / `C.k`, the length re-read every round |
| `ys = xs;` | `{ P.s[list_set_len(Ry, len(xs))]; for i: ys[i] = xs[i]; }` |
| `xs = [a, b];` | `a`, `b` into temporaries, then clear and push |
| `let xs: T[..] = ...;` | the hidden global is cleared, then filled |

A native that fails returns -1, so the next instruction is a bounds check that cannot pass. The program therefore stops
**at that statement on every back end**, also where a pending trap is otherwise noticed only at the next budget check; the
native has raised the real reason and text as a pending trap, and hosts report that one (`effective_trap`).

### 4.3 Rules: owners, copies, views

| Question | Rule | What a mistake says | Proved by |
|---|---|---|---|
| Who owns a list? | The place it is declared at. A program has as many lists as it has places, known when it is compiled (at most 65,536) | | `list_store` (places of nested arrays and structs) |
| When is it freed? | With the module. Never while its code can run | | `list_safety` under guard pages |
| Global | Starts empty. `= []` or nothing | `a growable list starts empty: fill it in your @entry function` | `valid_list_global`, `sema_invalid_list_global_init` |
| Local | Its declaration empties it, every time it runs. The memory is kept, so a list used each tick allocates nothing once it has grown, also when it is local | | `valid_list_local_loop`, `list_safety` (allocation count) |
| Local in a function that can run again before it ends | Refused: one declaration is one list. The check follows direct calls, and from an indirect call, a lambda call, `coroutine_next` or `thread_join` to every function whose handle is taken | "the list 'near' is declared in 'walk', and 'walk' can run again before it ends (walk calls visit, visit calls walk): declare it in the caller and pass it in, `fn walk(near: Enemy[..])`, or make it a global" | `sema_invalid_list_local_recursive`, `_mutual`, `_handle`, `_lambda`; `valid_list_param_recursive` |
| Local in a coroutine | Refused in every function that reaches a `yield` | `'walk' yields, so two coroutines of it would share the list 'near': make it a global` | `sema_invalid_list_local_yield`, `valid_list_global_coroutine` |
| Struct field | Allowed when the struct is a global, or an element of a global array, or a field of one | `Level holds a list (walls), so it can only be a global: a list is never copied along with a struct` | `valid_list_struct_field`, `sema_invalid_list_struct_local`, `_param`, `_return`, `_elem`, `_new` |
| Parameter `l: T[..]` | A reference: what the callee does, the caller sees. It cannot be stored, captured or returned | `arg 1 of 'add': expected a list Vec2[..] it can grow, got Vec2[]; pass the list itself` | `valid_list_param`, `valid_list_param_handle`, `sema_invalid_list_param_view` |
| Returned value | Not possible | "a function cannot return a list: take it as a parameter and fill it, `fn near(out: Enemy[..])`" | `sema_invalid_list_return` |
| Threads | In-context threads (`thread_spawn`) hand the context over at `thread_join`, so one runs at a time and they share global lists. A host that runs several contexts **at once** over one module must not register the natives; keyed builds refuse the types | `growable lists are not available here` | `list_store` (two threads through `thread_join`), `sema_invalid_list_no_host` |
| A trap in the middle | Each native either does all of its work or none. Lists keep what they had; after `resume` on the console they are usable; a local list is emptied by its next declaration | | `console_headless_test`, `list_safety` (trap after each native) |
| `throw` over a frame with a local list | Nothing to undo | | `valid_list_throw` |
| What does a copy mean? | `ys = xs;` copies the elements, like `T[..N]` and `T[N]`. Two places never share memory. `xs = xs;` changes nothing | for `let ys = xs;`: "write the type, `let ys: Vec2[..] = xs;` (this copies the elements)" | `valid_list_copy`, `valid_list_copy_self`, `sema_invalid_list_let_untyped` |
| Copying a struct that holds a list | Refused, wherever a value of that type is used other than as the base of a path. The check is a walk over the finished tree that **allows** only those bases | "cannot copy a Level: it holds the list 'walls'; copy the fields you need, and the list with `a.walls = b.walls;`" | `sema_invalid_list_struct_copy_*` (let, assignment, argument, return, literal, ternary, for-each, push, capture) |
| Where does a `T[]` come from? | From `xs[..]`, never by itself | "arg 1 of 'total': expected Vec2[], got the list Vec2[..]; pass a view of it, `trail[..]`" | `sema_invalid_list_as_slice` |
| How far may a view go? | Down into calls and into locals; not into a return, a global, a struct field or a native that keeps it | `a view of a list cannot leave this function: the list can move when it grows; keep using 'trail' itself` | `sema_invalid_list_view_return`, `_global`, `_field` |
| The list **grows** while a view is alive, also in a call that was given both | If it had room, the view goes on showing the list. If it had to move, the view shows the old block: the elements as they were at that moment, and what is written through the view no longer reaches the list. When a list moves is fixed (§4.7), so this is the same on every machine | documented | `valid_list_view_after_grow`, `valid_list_both_args` |
| It shrinks or is cleared | The view keeps its length and shows what still lies there, as with `T[..N]` | documented | `valid_list_view_after_clear` |
| An element reference | There is none in the language. Inside one statement: the value is worked out first, then the index, then the element is looked up | | `valid_list_eval_order` |
| `xs[i] op= f()` | As a statement, `f()` runs first, then the element is looked up. Inside another expression it is refused | `write this assignment on its own line: its right side calls a function, and the list may move while it runs` | `valid_list_compound_call`, `sema_invalid_list_compound_nested` |
| Lambda | Cannot capture a list, a map or a reference to one | `a lambda cannot capture the list 'near'; make it a global` | `sema_invalid_list_capture` |

### 4.4 Errors at run time

No new trap reason. A list error is a **bounds check** with its own text; the quota is **out of memory**; work is
**budget exceeded**.

| Mistake | Text |
|---|---|
| `xs[i]`, `xs[a..b]` out of range | as for an array; `--debug` shows index and length |
| `pop` on an empty list | `pop: the list 'trail' is empty` |
| `insert` / `remove` / `remove_swap` out of range | `insert: index 7 is outside the list 'trail' (3 elements)` |
| `m[k]` with an unknown key | `the map 'loot' has no key 17: test with has(loot, k) or read with get(loot, k, d)` |
| `reserve(xs, n)`, `n < 0` | `reserve: 'trail' cannot hold -1 elements` |
| the quota | `the list 'trail' needs 2097152 bytes more, and the lists of this program may use 16777216` |
| the pair in the place is not the one the store published (a host overwrote it) | `the list 'trail' was changed by the host` |

`remove(m, k)` with an unknown key does nothing. A trap ends the call; `try` does not catch it (as for every trap).

### 4.5 Iteration and order

- **Lists:** elements 0, 1, 2, ... while `i < len(xs)`, the length re-read every round. A `push` in the body is visited.
  Removing the current element makes the next one move into its place and be skipped. Never unsafe: every read is checked
  against the length of that moment.
- **Maps:** `for (k in m)` gives the keys **in the order they were first put in**. Writing `m[k] = v` for a known key keeps
  its place; `remove(m, k)` keeps the order of the others; a key that is removed and put in again goes to the end.
- **Why it is the same on every machine:** keys and values lie in two dense arrays in insertion order, and the loop only
  walks the key array. The hash table answers "where is this key" and is never walked. The hash is a fixed integer mix
  with no seed and no address in it, so even the work charged to the budget is the same.
- Changing a map while walking it follows the list rule; it does not trap (the first version wanted a modification count).
- `remove`, `insert` or `clear` written directly in the body of a `for` over the same path is a **warning**: `this removes
  from the list being walked, so the next element is skipped; use an index loop, or collect first and remove after`.

### 4.6 Elements and keys

- **Elements and values:** phase 1's rule, `tc_plain_data`: integers, floats, `bool`, enums, and structs, fixed arrays and
  bounded lists of those. No pointer of any kind, so whatever bytes an old view shows are only numbers. Not allowed:
  strings and other handles, `fn` handles, slices, lambdas, `*T`, growable lists and maps.
  - `a list cannot hold string: elements are numbers, bool, enums, and structs, arrays or bounded lists of those`
  - "a list cannot hold lists: use an array of lists, `Part[..][16]`, or bounded lists, `Part[..8]`"
- **Keys:** integers, `bool`, enums. `a map key must be an integer, bool or enum (got f32)`.
- In `map[K]V` every suffix after `V` belongs to `V`: `map[u32]i64[4]` is a map to arrays. An array of maps is a global
  array of a struct with a map field.

### 4.7 Growth, quota, budget

- **Capacity:** 8 elements at the first push, then doubled. `reserve(xs, n)` on a list without memory gives exactly `n`;
  later it gives `n` or twice the capacity, whichever is more (else a loop of small `reserve` calls would pile up old
  blocks). Never less than before: `clear` keeps the memory. At most 2^31 - 1 elements.
- **A list that moves keeps its old blocks** until the module goes. They add up to less than the current block, so a list
  uses at most twice its capacity; `reserve` avoids it. This is what makes views safe without counting them.
- **Quota.** Blocks (old ones too), index tables and 64 bytes per used list count. `ember` and the other desktop hosts
  charge the `StoreQuota` that strings and arrays use (256 MiB, `--mem-limit`). The console gives each game its **own
  quota of 16 MiB**, because its contexts live for one call.
- At the quota, or when the allocator returns null: nothing changes, the native raises `OutOfMemory` and returns -1.
- **Budget.** A native charges before it changes anything. With `b(x) = x / 16` for moved or zeroed bytes: growing
  `b(old bytes)`; `insert`/`remove` `b(shifted bytes)`; a map operation `probes / 4`, plus `b(old bytes) + entries / 2`
  when it grows, plus `b(shifted bytes) + table size / 16` for `remove`. If that is more than what is left, nothing
  happens and the call ends with `budget exceeded`. Keys chosen to collide therefore cost what they take.

### 4.8 Operations

Type-directed as in phase 1 (a user function of the same name still works for other types), as `push(xs, v)` and
`xs.push(v)`. Units are what the rewritten tree costs, measured with stand-ins on `1a9b4392`; §4.7 comes on top. A
fixture pins them.

| Operation | Result | Traps | Time | Units |
|---|---|---|---|---|
| `xs[i]` | element | `i` outside | O(1) | 9 (array 5, `T[..N]` 9) |
| `len(xs)`, `xs.len` | `i64` | | O(1) | 8 |
| `push(xs, v)` | statement | quota | O(1), when it moves O(n) | 25 (`T[..N]` 24) |
| `pop(xs)` | element | empty | O(1) | 16 |
| `insert(xs, i, v)` | statement | `i > len`, quota | O(n - i) | about 30 |
| `remove(xs, i)` | statement | `i` outside | O(n - i), keeps the order | 20 |
| `remove_swap(xs, i)` | statement | `i` outside | O(1), the last one fills the hole | 20 |
| `clear(xs)` | statement | | O(1) | 20 |
| `reserve(xs, n)` | statement | `n < 0`, quota | O(n) | 20 |
| `for (x in xs)` | | | | about 26 a round |
| `m[k]` | value | unknown key | O(1) | 19 |
| `m[k] = v` | statement or value | quota | O(1), when it grows O(n) | 25 |
| `has(m, k)` | `bool` | | O(1) | 15 |
| `get(m, k, d)` | value or `d`; `d` is worked out only when needed | | O(1) | 26 |
| `remove(m, k)` | statement; an unknown key is no error | | O(n), keeps the order | 20 |
| `len(m)`, `clear(m)`, `reserve(m, n)`, `for (k in m)` | as for lists | | | |

- The name `remove_swap` is phase 1's. `swap_remove` answers `the list operation is remove_swap(xs, i)`.
- `cap(xs)` answers `a growable list has no fixed capacity: use len(xs), or reserve(xs, n) to make room at once`.

**Speed (x64 JIT, 200,000 element reads, loaded host):** array 2.2 ns, `T[..N]` 2.8, list 4.2, list by reference 5.0;
`array_get_i64` 8 (measured 2026-12-17). For a hot loop, `let v = xs[..];` first gives the speed of a slice.

### 4.9 Natives that take `T[]`, and hosts

- `xs[..]` is a `T[]`, so every native that takes a slice takes it: `string_from_slice(bytes[..])`, `blob_save(buf[..], 0)`.
  A native that writes writes into the list; it cannot change its length. A native registered with `retains` refuses it.
- `array_*` and `map_*` are untouched, and nothing converts between the two worlds.
- **A host offers lists by registering the natives and making a `ListStore`** for its globals block. Without the natives
  sema says `growable lists are not available here`; without the store the first operation traps.

| Host | Lists |
|---|---|
| `ember run`, `test`, `bench`, `--tick`, `live` | yes |
| console: interpreter, JIT, web module | yes; Reset empties them, a hot swap keeps a list whose element layout is unchanged |
| web IDE (`ember_wasm`), `game_host` | yes |
| `emit-em`, `bundle`, `--load-em`, `link` | no: an image could carry a forged pair. Writer and loader refuse the types |
| self-contained `emit-wasm`, filters, VST | no: no allocation in audio code, no memory shared with a store |
| `@realtime` functions | may read a list, not change it (`push on a growable list may allocate`) |
| `@shader`, keyed builds, `constexpr` functions | no |

### 4.10 The store

`src/list_store.{hpp,cpp}`, core library, no dependency on an extension:

```cpp
struct ListPlace { uint32_t off, esz, ksz; std::string name; };     // ksz != 0: a map
std::vector<ListPlace> list_places(const Program&, const GlobalsBlock&, const StructLayoutTable&);
class ListStore {
    ListStore(uint8_t* base, size_t size, std::vector<ListPlace>, std::shared_ptr<StoreQuota>);  // registers [base, base+size)
    ~ListStore();                                                    // unregisters, frees every block
    void adopt(ListStore& old, uint32_t old_off, uint32_t new_off, uint32_t bytes);              // hot swap
};
void register_list_natives(std::unordered_map<std::string, NativeSig>&);
```

- **Natives:** `__ember_list_push`, `_insert`, `_pop`, `_remove`, `_remove_swap`, `_set_len`, `_reserve`;
  `__ember_map_find` (silent), `_at` (with the message), `_put`, `_remove`. All are `(uint8_t* place, int64_t n[, int64_t
  arg]) -> int64_t`: a shape the interpreter, the console's `shape_ok` and the wasm import table have today. Marked
  `slice_readonly`, or the wasm emitter would copy string literals in every function that uses a list.
- **Every native starts the same way:** find the store whose range holds `place` (a process-wide table; a thread-local
  cache in front is dropped whenever a store comes or goes); find the place by its exact offset; compare the pair there
  with the one the store published. Equal: go on. All zero: the host reset its globals, the list is empty, its blocks are
  used again. Anything else: refuse. Element and key size come from the store, never from the caller.
- Natives take the context from `store_context()`. They do not call back, do not recurse and need a few hundred bytes of
  stack, so the byte stack limit needs no change.
- New blocks are zeroed. `list_set_len` zeroes what it adds.
- One lock per store, held for the length of one native.
- `adopt` moves the blocks of kept places to the new module's store and refuses a place whose element or key size differs;
  the old store then frees the rest.

### 4.11 Why no script can reach memory that is not its own

1. An element access is a slice access: one pair is read, the index is checked against its length, the address comes from
   the same pair. That is the check every slice has today, on every back end.
2. Every pair a native ever published names a block that was at least `len` elements long, and blocks live as long as the
   module. So **any** published pair, however old, wherever it was copied to, stays inside memory of this module.
3. A block belongs to one list for good, so an old view always meets elements of its own type; and elements and keys hold no
   pointers. Writing through an old view can spoil the script's own numbers and nothing else.
4. A native acts only on a registered place, with sizes from the store. A wrong address, index, key or length ends in -1.
5. Nothing is kept across a call: natives are ordinary `CallNative`s, which every pass treats as writing all memory
   (`thin_effects.cpp`), so no pass can move a read of a pair over one.
6. What rests on sema (views stay in the frame, no copies of structs with lists, no re-entry) protects the **meaning**.
   If one of those checks had a hole, 1 to 4 still hold.

**What this does not cover:** a host that runs two contexts at the same moment over one globals block can read a pair
while it is being changed. The same is true of slice globals today; such hosts do not register the natives (§4.9).

### 4.12 Left out of this job, and why

| Left out | Why | Instead |
|---|---|---|
| Lists in lists, lists as map values | they would have to be made and freed while the program runs: the one thing this design avoids | `Part[..][16]`, `map[u32]Part[..8]` |
| Returning a list; local lists in functions that re-enter or yield | the same | a parameter to fill |
| `delete`, shrinking, giving old blocks back early | freeing is what makes views dangerous; at most twice the memory | `clear` |
| Strings, handles, `*T`, lambdas as elements; string, float and struct keys | GA-RT-01 for strings; NaN for floats; the rest later | ids, enums |
| `.em`, `bundle`, `link`, self-contained wasm, filters, shaders, keyed builds | an image can carry a forged pair; no allocation in audio code | |
| A resolve op, `push` without a call | measure first; both can be added without changing the language | `let v = xs[..];` |
| `resize`, `sort`, `keys(m)`, `values(m)`, `for (k, v in m)`, copying a map, bridges to `array_*` | not needed for this job | loops |
| `pool[spawn()]` on a **bounded** list where `spawn` pushes to `pool` | traps today (the length is read before the index); changing it would change units | queued in `TODO.md` |

### 4.13 The review's R3, one by one

| R3 | Answer |
|---|---|
| 1 view depth across coroutines and workers | gone: no depth, no limbo; blocks live with the module |
| 2 limbo grows without bound | old blocks of one list add up to less than its current block |
| 3 interior pointers | values first, then the index, then the lookup; natives return an index, never an address |
| 4 a resolved header reused across a call | there is none; pairs are read again after every call |
| 5 foreign handles | there are no handles; a place is found by its address and must be registered |
| 6 a null list passed to a helper | a reference is the place itself, so the first push of a helper fills the caller's list |
| 7 a view of a null list | is the empty pair; nothing is written |
| 8 one table or chunks | neither is needed |
| 9 carts never get reclamation | nothing to reclaim: the number of lists is fixed, memory follows the largest use |
| 10 hashing | fixed mix, load at most one half, probes charged before the change |

### 4.14 What was tried

On `1a9b4392` with script functions standing in for the natives (they publish a pair from another global array):
31 cases over the shapes of §4.2.3, places in arrays and structs, references through function handles, two references to
one list, a view and a reference in one call, moves inside loops, status and missing-key traps. **Interpreter, x64 JIT,
ARM64 JIT and interpreter (qemu) and WebAssembly (imported memory) gave the same results, traps, positions and units**,
with no passes and with the default passes, and without a change to any of them; the x64 tree-walker gave the same results
and traps. Only the conformance suite's hash of the globals differs, because it hashes addresses: it must hash the
contents of lists instead.

The same probes show what happens without the rules above: `xs[grow()] = v` and `xs[i] += grow()` write into the old
block, and `xs[spawn()]` traps. They become the fixtures `valid_list_eval_order` and `valid_list_compound_call`.

---

## 5. Options (the user picks the spelling)

(Kept as the record of the choice. "§4's core", handles, `delete`, view retirement and `HandleResolve` in §5 to §7 mean the first version of §4, which §4.2 replaced.)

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
  - (First version, replaced by §4.2.) Lists and maps are handles into a core, per-context store, with explicit `delete`, generation-checked handles, the GA-SAFE-03 quotas and OOM trap, frame-bound `T[]` views protected by buffer retirement, inline element access through one appended `HandleResolve` op, insertion-ordered maps that trap on a missing key, and GC tracing added later.
- **Spelling: A1** (`T[..N]`, `T[..]`, `map[K]V`).
  - It is the least template-like: an array suffix family plus Go's pre-generics map.
  - It matches `T[N]`, `T[]` and batch 3's `s[..b]`.
  - Every form is a parse error today, so it is purely additive.
  - B is the runner-up if the user prefers explicit words over `[..]`.
- **Ship bounded lists first.** They fix the cart pool pattern (mosskeep, homefire, cinder_run) with no runtime, no quota and no dependency on batch 2, and they validate the builtin names and view rules before any heap work.
- **Do not pursue C or D** as the primary design. C's per-call cost and missing views fail the efficiency goal; D cannot run in carts and depends on the open UAF.

---

## 8. What changes where

Phase 1 is merged; its column is gone. **Not touched by phases 2 and 3:** `thin_lower.cpp`, `thin_interp.cpp`,
`codegen.cpp`, `thin_emit.cpp`, `thin_emit_arm64.cpp`, `thin_emit_wasm.cpp`, `thin_effects.cpp`, `thin_ir*`,
`context.hpp`, the passes. A change that seems to need one of them is a sign that the rewrite in sema is wrong.

| File | Lists | Maps |
|---|---|---|
| `src/list_store.hpp`, `src/list_store.cpp` (new) | `ListPlace`, `list_places`, `ListStore` (registry by address, blocks, growth, quota, budget), seven natives, `register_list_natives`; a guard-page allocator and mutants for the tests, compiled only into test targets | the index table, the hash, four natives |
| `src/typed_containers.hpp` | names and predicates (`is_growable`, `is_list_ref`), `is_bounded_name` asks for digits | `is_map` |
| `src/parser.cpp` | `T[..]`; a local list becomes a hidden global plus a marked `let`; a list global needs no initializer | `map[K]V` (the "planned" errors go) |
| `src/ast.hpp`, `src/types.cpp` | a kind on synthesized structs; a mark on generated native calls (argument types are not checked again); `to_string` prints a reference as `Vec2[..]` | the same |
| `src/sema.hpp`, `src/sema.cpp` | the rewrites of §4.2.3 next to phase 1's `tc_*` functions; references as parameters and in function types; the frame-view class; the copy walk; the re-entry check; the messages of §4.3; `NativeSig::reenters`; `@realtime` | key rules, `has`, `get`, `m[k] = v` |
| `extensions/coroutine/ext_coroutine.cpp`, `extensions/thread/ext_thread.cpp` | `reenters` on `coroutine_start`, `coroutine_next`, `thread_spawn`, `thread_join` | |
| `src/em_writer.cpp`, `src/em_loader.cpp` | refuse the types and the natives | the same check |
| `examples/ember_cli.cpp`, `ember_wasm.cpp`, `game_host.cpp`, `ember_check.cpp`, `sema_check.cpp` | register the natives; the running hosts make a `ListStore` after the globals block | |
| `console/core/console_runtime.cpp` | `Module` gets a quota and a `ListStore`, declared after `gb_store` so that it goes first; `plain_type` and the fingerprint accept list types; `migrate` calls `adopt` | fingerprint of the key |
| `console/core/console_device.cpp`, `ember_console.hpp` | the natives through `reg<>`, outside the numbered console natives; `kMaxListBytes` (16 MiB); a new runtime version, so that an older Pocket says it is too old | |
| `console/core/shader_prep.cpp`, `console_shader.cpp` | a `@shader` that names a list is refused with a message | |
| `tests/backend_conf/backend_conf_runner.cpp`, `run_wasm.cjs`, `imported/lists.ember` | the natives there and their JavaScript twins; the hash of the globals covers the contents of lists, not addresses; a pending reason wins over a bounds check too | `imported/maps.ember` |
| `CMakeLists.txt` | the new file in the core library and in the wasm targets; the test targets | |
| `docs/spec/TYPE_SYSTEM.md` §17, `MEMORY_AND_GC.md` (a sixth ownership category; the outdated C5 text), `SAFETY_AND_SANDBOX.md` (host checklist), the guide's types and arrays pages, `ai-skills/ember-language/SKILL.md` | yes | yes |

The web modules must be rebuilt once at the end (`console/web_module_inputs.txt`).

---

## 9. Phases, commits and tests

- [x] **Phase 0 and phase 1:** the GC-view fix and bounded lists. Merged.

### 9.1 Phase 2, growable lists: order of commits

Each commit builds, passes the whole suite and leaves every existing program with the same results and units.

1. **The store.** `list_store.{hpp,cpp}`, `list_store` unit test, guard allocator, mutants. Nothing uses it yet.
2. **Global lists.** `T[..]` for globals, fields of global structs and elements of global arrays: `len`, index, view,
   `push`, `pop`, `insert`, `remove`, `remove_swap`, `clear`, `reserve`, `for`; index first, right side first; the copy
   walk; `ember_cli`. With `list_safety`, so that memory is under guard pages from the first program on.
3. **References.** `l: T[..]` in functions and function types.
4. **Local lists and copies.** Hidden globals, the re-entry check, `ys = xs`, `xs = [a, b]`.
5. **The other hosts.** Console (interpreter, JIT, web module, Reset, hot swap), web IDE, `game_host`, the conformance
   suite with the JavaScript twins; refusals in `.em`, `bundle`, `link`, shaders, filters, `@realtime`.
6. **`list_model`** and the soak test.
7. **Documents.**

### 9.2 Phase 3, maps: order of commits

1. **The map half of the store**, with its unit tests and mutants.
2. **Global maps:** `m[k]`, `m[k] = v`, `has`, `get`, `remove`, `len`, `clear`, `reserve`, `for`.
3. **References and local maps** (the code of phase 2), the hosts, the JavaScript twins.
4. **`list_model` with maps**, the order fixture, the colliding keys.
5. **Documents.**

### 9.3 Tests that prove memory safety, each with a control that must fail

JIT code is not instrumented by ASan, so the main proof is an allocator, not a sanitizer: every block ends at an
unreadable page, and a freed block is unmapped and its addresses are not used again. A wrong access on any native back
end then kills the process. Each program runs in a child; death by a signal is a failure.

| Test | Proves | Control: this must make it fail |
|---|---|---|
| `list_safety`: the hostile programs (every row of §4.3 and §4.4, views and references across growth, loops that move, shrink and clear, a trap after every native) on the interpreter, the x64 JIT without and with passes, the tree-walker, and ARM64 under qemu | no access outside live blocks | the store built with one fault at a time: (1) growth frees the old block; (2) a block is made for half its capacity; (3) the length published is one too large; (4) `insert` moves one element too many. Every fault must kill at least one program on every back end |
| the same corpus under ASan and UBSan on the interpreter and the store | the natives themselves | fault 1 must be reported as use after free, fault 4 as an overflow |
| `list_store`: a place that is not registered, one byte off, in another module, a pair changed by the host, a negative or huge index, a key and size mismatch | a native acts only on its own places | fault 5: the place check is off, and a script array is taken for a list |
| the sema fixtures of §4.3 | copies, views and lists cannot go where they must not | every negative fixture has a positive twin that differs only in the forbidden part and must run; `ember test` fails when a negative one compiles |
| quota: `--mem-limit` small, on every back end | nothing changes, the same trap and text everywhere | fault 6: the native returns 0 instead of -1; the result differs |
| 10,000 keys that collide (the mix can be inverted, so they are computed) | the budget ends it: work per unit stays under a fixed bound | fault 7: probes are not charged; the bound is broken |
| `list_model`: 2,000 random programs with fixed seeds against a plain model in C++ (vectors, and a vector of pairs for maps), all back ends | results and order | fault 8: growth of a map loses one entry; fault 9: map `remove` fills the hole with the last entry. Both must be found by the same seeds |
| 100,000 ticks with a global and a local list | nothing is allocated after the first ticks (the store counts) | fault 10: `clear` gives the memory back; the count grows |
| console: hot swap with lists kept, changed and removed; Reset; `resume` after a trap | blocks follow their pairs | fault 11: `adopt` is not called; the kept list points into the freed module and the guard page kills the test |
| conformance suite with `lists.ember` and `maps.ember` | the same result, trap, position, units and contents on five back ends | `CONF_PERTURB` on each back end (exists) |
| the whole corpus and every cart against the base commit | existing programs unchanged, units too | one unit added to `len` on a slice in a test build must be reported |

### 9.4 Later

- [ ] **Phase 4:** `resize`, `keys(m)`, `values(m)`, `for (k, v in m)`, a copying bridge from `array_*`, `.em` support with a loader that knows list places, `push` without a call when there is room (if a game needs it). (2026-12-26: `resize`, `keys(m)`, `values(m)`, `for (k, v in m)` and `for (i, x in xs)` done. The box stays open for the `array_*` bridge, `.em` support and `push` without a call.)
- [ ] **Phase 5:** strings as elements and keys, after GA-RT-01.

---

## 10. Open questions for the user

All are answered: by the user (1), or by the recommended answers and the settled design of 2026-12-24.

| # | Question | Answer |
|---|---|---|
| 1 | Spelling | **A1** (the user, 2026-12-17) |
| 2 | `push` on a full bounded list | traps (phase 1) |
| 3 | Reading an unknown key | traps, as a bounds check with its own text; no new reason |
| 4 | Order of a map | insertion order |
| 5 | Lifetime | with the module; no `delete`, no collector |
| 6 | Null lists | there are none |
| 7 | Lists and maps in games | yes, with 16 MiB a game |
| 8 | Named capacities | done in phase 1 |
| 9 | `const` lists | refused, they would stay empty |
| 10 | Another context | hosts with several contexts at once do not offer lists |
| 11 | Changing while walking; views across `yield` | allowed and defined (§4.5); safe, because blocks are not freed |
| 12 | Struct keys, text keys | later |
| 13 | Bounded lists by value | no (R2.1) |
| 14 | Bridges to `array_*` | later (phase 4) |
| 15 | The GC-view bug | fixed |

---

## Appendix: probe files

Run in 2026-12-17's scratch folder with the b3 `ember_cli` at `fd49e36`; not kept.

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

Evidence tags: **[probe]** = run with `design/bin/ember_cli`, with no passes and with the full `--passes` list; **[source]** = read in the b3 worktree; **[reasoning]** = not executed, follows from the design text.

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

(Answered one by one in §4.13, 2026-12-24.)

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

(All closed: phase 1 applied the bounded-list items, §4.2 to §4.14 replaced the text the others corrected.)

- [x] §3.2: replace "pass by hidden pointer, as for `T[N]`" with "not passable in phase 1, like `T[N]`"; drop open question 13.
- [x] §4.1 / §4.9: state the `len <= N` invariant and its protections, or keep two checks and fix the cost claim.
- [x] §4.1: note that `= [a, b]` on a global is new initializer work; add a zero-init fixture requirement for locals.
- [x] §4.1 / phase 1: reject views of a bounded list reached through `*T` until the p16/p17 fix.
- [x] §4.5 / §4.8: make "desugar container for-each in sema" the plan; record that for-each over `T[N]` is rejected today.
- [x] §4.3: replace "cleared on trap or host return" with snapshot-and-restore; reject list views live across `yield`; add the worker-trap and coroutine cases to the phase 2 fixtures (ASan).
- [x] §4.3: bound limbo in a frame that never returns, or document and test the `OutOfMemory` outcome.
- [x] §4.3: list the four interior-pointer cases of R3.3 as lowering rules with fixtures.
- [x] §4.8: every call invalidates `HandleResolve` results and header loads; classify the op like `GcDerefCheck`.
- [x] §4.2: fix the foreign-handle check (context tag or process-wide generations) and add an element-type id to the header.
- [x] §4.2 / open question 6: replace the lazy-allocation rule with one of R3.6 (a)–(c); add the "append through a parameter" case to the open questions.
- [x] §4.2: a view of a null list must not write the static header.
- [x] §2.7: resolve (d) vs (e); give the committed table size per host.
- [x] §4.2 / §9: decide nested-container freeing on `delete` and the hot-swap sweep; state that carts never get phase 5.
- [x] §4.5: meter map probes and rehash under the budget, charging before mutation.
- [x] §3.3: add `get`, `cap`, `values` to the collision inventory; adopt type-directed builtins.
- [x] §5 / §6: rate option C "fair" on the generics reading; change "inline element access on every backend" to "on the JITs".
- [x] §9: split phase 0; make the per-context table the phase 2 baseline and send (d)/(e) to batch 2.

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

## Phase 3 status (2026-12-24): maps built

Built on `feat/growable-lists-maps` after the lists (see TODO.md for the open points).

**As designed:** the 32-byte place, dense key and value arrays in insertion order, a private index that is never walked, the four natives,
`clear`/`reserve` through the list natives, `m[k]` as `C.v[map_at(R, k)]`, `m[k] = v;` in the push shape (value into a temporary, then the
native, then the store, so the block is looked up after the native ran), `has`, `remove`, `for (k in m)` over the key array, all rules of 4.3.

**Deviations, decided while building:**

- `get(m, k, d)` is `find(m, k) >= 0 ? v[at(m, k)] : d`: two lookups, 38 units for the statement `s += get(m, k, 0)` (the table said 26 for the
  form with a hidden temporary). The key of `get` must be a pure expression (it appears twice). A single lookup needs a hidden temporary in
  an expression, which sema has no place for.
- `m[k] = v` is only a statement (nested in an expression it is an error); a key that calls a script function is refused in a read or in
  `get`, but allowed in the statement `m[f()] = g();` (the key and the value go into temporaries first).
- Measured units (x64, same on every back end, statement included): `s += m[k]` 22, `m[k] = v;` 32, `m[k] += v;` 22, `if (has(m, k))` 21,
  `get` 38, `remove` of a missing key 22, `len(m)` as a statement `s += len(m)` 10, `clear` of an empty map 18, an empty statement `s += 0` 5.
- The index table is sized at the smallest power of two that is at least twice the capacity (at least 4) and rebuilt on growth and on `remove`;
  its slots are charged: growth `bytes moved / 16 + entries / 2 + rebuild probes / 4`, `remove` `bytes shifted / 16 + slots / 16 + rebuild probes / 4` (review 2026-12-24: the rebuild was free, and colliding keys bought seconds per tick with it), a lookup `probes / 4`,
  clearing a map that has entries `slots / 4`. The probes of the insertion that follows a growth belong to the growth charge.
- A map holds at most 2^28 entries.
- The key in the trap text is printed as the `i64` the native got (a `u64` key above 2^63 prints negative).
- Fault 1 (an old block freed) cannot be seen by a script that only uses maps, because a script never holds a map's pair across a native;
  `list_store_test` reads old map blocks after growth instead. Faults 7 to 9 are the map faults.

## The store as 32-bit code (2027-01-02)

`tests/run_wasm_lists.sh` (ctest `wasm_lists`, CI job `wasm`) runs what the web console runs on, with pointers and sizes of four bytes: `list_store_test` as a whole, the same with each of the store's built-in faults, and every list and map program of `tests/lang` through `ember_wasm`. Nothing in the store had to be changed. `ember_wasm` registers the lists' natives and makes a `ListStore` now, as `ember_cli` does; `--mem-limit N` sets what a script may hold. Where there are no guard pages the test's allocator puts sixteen bytes of its own behind every block and looks at them in the end; without that, "insert moves one element too many" went unseen.
