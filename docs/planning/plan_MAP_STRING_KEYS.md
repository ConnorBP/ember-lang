# Maps with words as keys: `map[string]V` (GA-LANG-14, plan)

Status: plan, 2026-12-25, written against `d64893c6`. No code yet. It builds on `plan_TYPED_CONTAINERS.md` 4.2 to 4.14 (lists and
maps) and uses its short forms: `P` the place, `R` its address (`P.s[..]`), `C` its core (`P.s[0]`).

**Verdict: it can be built now, and it does not need GA-RT-01.** The map never holds a string handle. It keeps its own copy of the
key's letters in the memory it already owns, and compares letters.

```ember
global ages: map[string]i64;
global lines: map[string]string;          // step 5
ages["Romi"] = 7;
for (k in ages) { text(k); num(ages[k]); }   // k is the text of the key
```

## 1. What is true today (tried on this commit)

| Tried | Result |
|---|---|
| `map[string]i64` | `a map key must be an integer, bool or enum (got string)`, in `ember run` and on the console |
| string handles (`ember run`) | GA-RT-01 is still open: 300,000 f-strings leave 83 MB behind, a literal passed as `string` about 100 bytes each time |
| the console | has no `string` at all. A text is a `u8[]`: a literal or a view. So keys must work with `u8[]`, and that is enough |
| `u8[] == u8[]` | compiles and compares **addresses**: `k == "Romi"` would be false without a word. A test build of the checker went over all 2,449 `.ember` files of the repository: none compares two slices |
| `xs[i]` outside a list | `bounds check: index out of range`, no name, no numbers |
| `console_run --watch` | `dots` gives `?`; `nums[0]` gives a **machine address**, `nums[1]` the length |
| `fn say(line: u8[]) { for (c in line) { push(cur, c); } }`, `cur` a global `u8[..32]` | refused with "the callee retains the pointer". A false alarm: only bytes are copied |
| the shape planned here (a third pair, entries with start and end, a text view each round), script functions in place of the natives | same result and units on the interpreter and the JIT, x64 (levels 0, 1, 2) and arm64 (qemu), and in WebAssembly |

## 2. The design

### 2.1 Who owns the letters, and when they are freed

The core of a map with text in it gets a third pair, the letters:

```
map[string]V  = struct { s: Core[1] }    Core = struct { k: map$key[]; v: V[]; b: u8[] }          48 bytes
map$key       = struct { a: u32; e: u32; h: u64 }     // start and end in b, the 64-bit hash        16 bytes
```

- **The map owns the letters.** `put` copies them to the end of `b`. The caller's text can go at once.
- `b` is one block of the module's `ListStore`: 64 bytes at first, then doubled, at most 2^31 - 1. It counts towards the 16 MiB of
  lists and maps (256 MiB in `ember run`).
- `remove` leaves the letters where they lie and counts them as free. `clear` starts `b` again at 0. No memory goes back to the system
  before the module goes, as for lists, so no view can ever point to freed memory.
- **When `b` is full:** if the live letters and the new ones fit into half of it, the live ones move to a **second block** of the same
  size, and the two blocks take turns. Else a block of twice the size is made, and the old ones are kept as a list keeps its old blocks. A map that adds and removes
  for hours therefore does not grow. All letter blocks together are at most four times the current one.
- Entries stay in the order they were put in, and so do their letters. The state depends on the operations only, never on an address.
- `h` lies in the entry, so growth and `remove` fill the index table again without reading a letter.

### 2.2 The largest key, and what work costs

- **A key has at most 255 bytes.** It then fits a small buffer on the stack (needed when the key is a view of the same map), and its
  length fits one byte in a save. A literal that is longer is a compile error. At run time only `m[k] = v` stops: `a key of the map
  'seen' can have 255 bytes, this one has 300`. For `has`, `get`, `remove` and `m[k]` such a key is simply not there.
- A key is bytes: case counts, `""` is a key, a byte 0 is allowed, nothing is normalised.
- **Hash:** `h = n; for every 8 bytes w (little end first, the last filled up with zeros): h = mix(h ^ w)`; for `n = 0` it is `mix(0)`.
  `mix` is the one number keys use. No seed, no address: the same everywhere. It can be attacked on purpose, so the price protects us:
- **Price.** A lookup costs `(4 * slots looked at + bytes hashed + bytes compared) / 16` units. Letters are compared only when hash and
  length are equal. On top: `n / 16` for storing `n` letters, `live letters / 16 + entries / 2` for a move of `b`; growth, `remove` and
  `clear` of the entries cost what they cost today, with a key size of 16. For short names this adds 0 or 1 unit.
- Everything is charged **before** anything changes. A lookup stops as soon as its sum is more than the budget can pay, so neither
  long nor colliding keys buy free work. Number keys and lists keep their units to the last one.
- A walk costs about 38 units a round (28 with number keys), measured with the stand-ins.

### 2.3 Spelling: every operation number keys have

| Source | Becomes |
|---|---|
| `m[k]`, `m[k] op= v`, `m[k].f = v`, `m[k][i]` | `C.v[at_text(R, k)]`; an unknown key stops: `the map 'ages' has no key "Romy": test with has(ages, k) or read with get(ages, k, d)` |
| `m[k] = v;` | value, then key into temporaries, `n = put_text(R, k)`, `C.v[n] = v` |
| `has(m, k)` | `find_text(R, k) >= 0` |
| `get(m, k, d)` | `find_text(R, k) >= 0 ? C.v[found(R)] : d`; the key appears once, so it may be any expression without a script call |
| `remove(m, k);` | `remove_text(R, k)`; an unknown key is no error |
| `for (k in m)` | the index loop of today with `let k: u8[] = C.b[C.k[i].a .. C.k[i].e];` |
| `len`, `clear`, `reserve(m, n)` | unchanged (`reserve` makes room for entries, not for letters) |
| `ys = xs;`, `let c: map[string]V = xs;`, `fn f(m: map[string]V)`, field of a global struct, local map | the code and the rules of today; a copy reads the source through views of all three parts taken before the clear |

- **What may be a key:** a literal, any `u8[]` (`name[..]` of a `u8[..24]`, a parameter, the `k` of another map) and, where the host has
  strings, a `string` (`ages[name + "x"]`). Anything else: `the key of this map is a text, got i64`. A literal is always taken as
  `u8[]`, so it never makes a handle.
- A key that calls a script function stays refused where it is refused today, with the same message.
- `map[u8[]]V` stays an error and says `write map[string]V: the map keeps its own copy of the text`. The others say `a map key must be an
  integer, bool, enum or string (got f32)`: four fixtures (`sema_invalid_map_key_float`, `_key_slice`, `_key_struct` and, in step 5, `_value_string`) change with it.
- **`a == b` and `a != b` of two `u8[]` compare the letters** (`text_eq`; `n / 16` units when the lengths agree). Without it a loop
  over names is a trap. Where the host has no such native it becomes an error. Other slices stay as they are.
- `k == s` with a `string`, and `println(k)`, stay errors and say what to write: `f"{k}"` (works today).

### 2.4 What a loop gives, and how long it lives

`k` is a `u8[]` that looks into the map's letters. No copy is made and no handle: a `string` per round would leak, see section 1.

- It may go down into calls and into locals (`if (ages[k] > best) { best = ages[k]; who = k; }` works), but not into a return, a global
  or a field: the rule for list views, with a message that names the map.
- It stays right after `remove(m, k)`, after changes to other keys and after growth. It can show other letters only after `clear`
  followed by new keys, or after the letters have moved **twice** (each move needs half a block of new text). The guide says it
  simply: use `k` in its round; after putting **new** keys into the same map, read it again.
- Writing through it (`k[0] = 'x'`, or a function that writes its parameter) is refused, with the check that protects `const` arrays. If
  a write ever got through, a lookup would miss that key. Memory stays safe.
- There is no `keys(m)`, as with number keys.

### 2.5 Values

- Everything a map can hold today: numbers, `bool`, enums, structs, arrays, bounded lists. No change.
- **`map[K]string` for every key type, `map[string]string` too (step 5).** The map copies the text (`map$text { a: u32; e: u32 }`, letters in
  the same `b`); `lines[k]` and `get(lines, k, "...")` give a `u8[]` with the rules of 2.4. A new text is always written at the end of
  `b`, so a text read before keeps its letters. No length limit but the memory. No `op=`, no writing into a text.
  Reason: a table of dialogue lines is one of the three wishes, and there is no good way round today (`lines[1] = "HELLO"` into a
  `u8[..64]` is an error, and a helper that copies the letters meets the false alarm of section 1).
- Step 5 can be cut without touching steps 1 to 4. Then `string` as a value stays an error.

### 2.6 Saves, hot reload, Reset, rewind

- **Saves:** nothing saves a map by itself, with number keys neither. A cart packs it into a list of bytes and calls `blob_save`. The
  guide gets the ten lines: length byte, letters, value.
- **Hot reload:** `migrate` keeps a map whose type and layout are the same. `map$key` is plain data, so its check works as it is;
  `ListStore::adopt` also hands over the letters, the second block and the counters.
- **Reset** zeroes the place: `acquire` sees six zero words, the map is empty and its blocks are used again.
- **Rewind:** the console has none today. If one comes, it must copy the blocks of lists and maps of every kind; letters are one more block.
- A trap in the middle leaves the map whole: each native does all of its work or none. A `put` that needs both more letters and more
  entries may have made room for one of them; nobody can see that.

## 3. The change on each back end

| Where | What |
|---|---|
| `src/parser.cpp`, `parse_type`, the `map[` branch | key type is the plain word `string`: core with `k: map$key[]`, `v`, `b: u8[]`. Step 5: value `string` gives `v: map$text[]` and `b` |
| `src/typed_containers.hpp` | `map_key_is_text(name)`, `map_value_is_text(name)`. Do not touch `is_pure_index_expr` and `clone_pure` (the other job changes them); with `found` they need no change |
| `src/list_store.hpp`, `ListPlace` | new last field `text` (bit 1 keys, bit 2 values), set by `PlaceWalk::walk` when the core has `b` |
| `src/list_store.cpp`, `Impl::Place` | `bblk`, `bcap`, `blen`, `blive`, `bspare`, `found`. `pair_bytes()` 16, 32 or 48; `acquire` and `publish` with the third pair; destructor and `adopt` with the new blocks |
| `src/list_store.cpp`, new | `text_hash`, `text_lookup` (stops at the budget), `ensure_letters` (second block, growth), then `find_text`, `at_text`, `put_text`, `remove_text`, `found`, `text_eq`, step 5 `set_text`. `build_table` takes the stored hash for text keys |
| natives | `__ember_map_find_text`, `_at_text`, `_put_text`, `_remove_text`, `_set_text`, `__ember_text_eq`: `(u8[], u8[]) -> i64`; `__ember_map_found`: `(u8[]) -> i64`. All `slice_readonly`, all in `kNames`. The number natives on a text map take a **string handle**, turned into bytes by a reader the host sets (`list_store_set_string_reader`); without a reader they refuse. A text native on another kind of place is refused |
| `src/sema.cpp` | the places that ask for the key type: `tc_validate_glists`, the `IndexExpr` branch, `tc_gmap_rewrite_assign`, `tc_glist_expr_call` (`has`, `get`), `tc_glist_rewrite_call` (`remove`), `tc_rewrite_foreach`, the copies in `tc_rewrite_list_let` and `tc_rewrite_list_assign`. One helper `tc_text_key` for "literal, `u8[]` or `string`". `is_local_array_view`: field `b` like `v`. `const_view_source`: a text of a map. `BinExpr`: `==` and `!=` of two `u8[]` |
| `src/sema.cpp`, the escape pre-pass | `lines[id] = line` with a parameter `line` copies, it does not retain. Small repair beside it: `build_prepass_env` gives the variable of a `for` over a slice its element type, which ends the false alarm of section 1 |
| interpreter, `src/thin_interp.cpp`, `call_native_typed` | one new call shape: pointer, length, pointer, length to `i64` (a pointer is 32 bits wide in WebAssembly, so the all-integer shape is wrong there) |
| JIT x64 and arm64, all levels; tree-walker | no change. A native call takes any number of words, and four fit the registers of every ABI, Windows too. The first fixture must prove it |
| WebAssembly (`thin_emit_wasm.cpp`, `console_wasm.cpp`) | no change: imports get their type from the signature. **The web modules must be rebuilt at landing** (due, not done here) |
| `tests/backend_conf/run_wasm.cjs`, `makeListStore` and `hash`; `backend_conf_runner.cpp`, `globals_hash` and the places it writes | the JavaScript twin: third pair, hash, second block, the same charges; the letters go into the hash of the globals |
| `console/core/console_device.cpp`, `shape_ok` | the shape `PIPI` returning `I` |
| `examples/ember_cli.cpp`, `extensions/string/ext_string.*` | `copy_bytes(handle, buffer, room)` under the string lock, handed to the store as the reader. It is called before the store's own lock is taken |
| `.em`, `bundle`, `link`, filters, shaders, hosts without lists | refuse as they refuse every map |

**Why it is safe:** a text is read as an ordinary sub-slice of a published pair, so both ends are checked on every back end. A wrong
entry can give a wrong text or a stop, never foreign memory. The store takes sizes from itself, and copies a key aside before it moves
anything (a key may be an old view of the block that is about to be written; for a text value the same, on the heap, only when it
lies in that block).

## 4. The two small items

**`xs[i]` out of range names the list and the length.** New text: `index 10 is outside the list 'nums' (7 elements)`, the words `insert`
and `remove` already use. No code, no unit and no instruction of any program changes, because the text is put together after the stop:

- `sema` notes the position, the name and "list" for every index into a growable or bounded list (`Program::index_names`).
- The JIT already records index and length at every stop on the console, and WebAssembly writes them into its trap record. Missing:
  `WasmCallResult` must pass them on (`WasmCart::call`), and the interpreter needs `interp_last_trap_ops` beside `interp_last_trap_loc`.
- One function builds the text. It is called at the three trap exits of `run_slot` in `console_runtime.cpp`, and by `ember run --debug`.
- When a native has raised the stop, its text stays. When two lists are indexed at one position, the old text stays.
- `ember run` without `--debug` knows neither line nor index and keeps its text. Arrays and `xs[a..b]` keep theirs, too.

**`--watch` with lists and maps** (`console_run`; the ROADMAP's open point). A new `debug::watch_value(name)` in `console_runtime.cpp`,
used by `print_watch`:

| Asked | Printed |
|---|---|
| `nums`, `dots` (list of structs) | `nums=5[0,11,22,33,44]` (the first 8, then `..`), `dots=5` |
| `nums[2]`, `nums[99]` | `22`, `none` |
| `stock`, `ages` | `stock=3{0:0,7:1,14:2}`, `ages=1{"Romi":7}` |
| `stock[7]`, `ages[Romi]`, `ages[Nobody]` | the value by its key, `none` when it is not there |

No blanks inside a value, so scripts that split the line go on working. Numbers and arrays print as today. `read_global_i64` and
`read_global_field_i64` stay, tests use them. `ember_pocket_native --watch` (GA-POCKET-11, reload while editing) is another job.

## 5. Steps

Each step is one commit, builds, and leaves every existing game with the same pictures and units.

1. The store: text keys, unit tests, faults.
2. The language in `ember run`: parser, sema, interpreter shape, `==`, string reader, fixtures, `list_safety`, `list_model`; the repair of the false alarm.
3. The JavaScript twin and the conformance scripts.
4. The console: headless sections, example `console/examples/inventory.ember`, then the two small items. These touch other files and can be built beside steps 1 to 3.
5. Text values.
6. Documents: guide `10-types.md` (the size limit of its web copy is close, keep it to about 30 lines), `TYPE_SYSTEM.md` 18, the skill file, TODO and ROADMAP. Due at landing: both web modules, their stamp, `ide_docs_data.js`.

## 6. Tests, each with the control that must fail

| Test | Proves | Control |
|---|---|---|
| `list_store_test`, also under guard pages: `""`, 1, 8, 9, 255, 256 bytes; a key that is a view of the same map, also while the letters move; both blocks; memory limit; a changed pair; the wrong kind of place; `adopt` | the store alone | new faults, each must fail: 11 text work not charged; 12 equal hash taken for equal text; 13 a move leaves the old positions in the entries; 14 a key is not copied aside before a move; 15 `adopt` forgets the letters |
| the same: 100,000 rounds of put and remove | memory stays flat | a variant that never uses the second block: the number of blocks grows |
| `list_safety/h_text_*`: `k` held across growth, removal, clear and moves; full blocks | no access outside live memory, interpreter and JIT | faults 1, 2 and 3 must now kill a **text map** program on each. Fault 1 could not be seen with maps before; a held `k` shows it |
| `list_safety/budget_text_collide` (keys of 16 bytes with one 64-bit hash, computed in the script) and `budget_text_long` (keys of 255 bytes) | the budget ends them | faults 7 and 11 let them run to the end |
| `list_model`, kind `text`: random operations against a list of pairs in Python, with colliding, empty and long keys, the order checked | results and order | faults 8, 9, 12 and 13 must be found by the same seeds |
| about 30 `tests/lang` files: every row of 2.3, value types, references, locals, copies onto itself, `who = k`, key from a parameter; every refusal with its message and a twin that runs; one file that pins units | the language, x64 and arm64 at levels 0, 1 and 2 | a refused file that compiles fails the suite |
| conformance script `text_maps.ember` | interpreter, x64, arm64 and WebAssembly agree in result, stop, position, units and contents | the native runner with fault 11 against the twin must be reported |
| `console_headless` and `console_headless_jit`: hot reload keeps, a changed type starts empty, Reset, 16 MiB, the message for a missing key, the example's picture | the console | a reload with another value type must **not** keep the map |
| `xs[i]` message on the interpreter, the JIT and the web: growable and bounded list, reference, field of a struct | one text everywhere | an array index must still give the old text |
| new ctest `console_run_watch` | the table of section 4 | the old reading prints an address, so the expected numbers cannot match |
| all carts and `tests/lang` against the base commit | same pictures, same units | exists (`cart_cmp`, conformance) |

`console_run_watch` goes into the `ctest -R` list of the Linux console job in `ci.yml`; the others join existing tests. `tools/ci/check_ci_coverage.py`
must say 0 problems. Until the web modules are rebuilt, the web tests need `EMBER_WEB_MODULE_DIR`, and the new example does not load in the committed module.

## 7. Left out, and why

| Left out | Why |
|---|---|
| Lists of texts `string[..]`, structs with a text in them | a text needs its map's letters; it can follow the same way |
| Lists or maps inside maps | not part of this job; they would have to be made and freed while the program runs |
| `string` handles as elements, f-strings on the console | that is GA-RT-01 |
| `keys(m)`, `values(m)`, `for (k, v in m)`, sorted walking | number keys do not have them either |
| Struct and float keys | asked by nobody; a float has NaN and two zeros |
| `switch` over a text | useful, but a feature of its own |
| Names in the message for arrays and for `ember run` without `--debug` | many pinned texts; the plain run does not know the numbers |

## 8. Risks

- **`==` of two `u8[]` changes its meaning.** Nothing in the repository uses it; a cart from outside might. Today it is only true for the
  same address, so relying on it is unlikely.
- **The JavaScript twin** must copy the second block and the charges exactly. The conformance script compares the letters, too.
- **`fix/robust-native`** changes `clone_pure`, the check of `IndexExpr` and the limits in `sema.cpp`. A text value read copies the path of its
  place five times (two for a number map) and counts towards its limit of 65,536 copied nodes; that is far away. Join the two before the last test run.
- Carts with text maps do not load on older programs and modules, as with lists and maps before.
