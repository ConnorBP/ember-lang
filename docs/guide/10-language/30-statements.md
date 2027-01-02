# Statements

This page is the full reference for every statement form in Ember: branching, loops, `switch`, `break`/`continue`, `return`, `defer`, expression statements, and block scoping rules. For a condensed list of the sharp edges called out below, see [50-gotchas.md](50-gotchas.md).

## if / else

```ember
if (health <= 0) {
    print_string("dead");
} else if (health < 25) {
    print_string("critical");
} else {
    print_string("ok");
}
```

The condition must be a `bool` expression. Ember has no "truthy" integers, there is no implicit conversion from `i64` (or any numeric type) to `bool`. Writing `if (count)` is a compile error, you must write `if (count != 0)`.

> **NOTE:** Every comparison operator (`==`, `!=`, `<`, `<=`, `>`, `>=`) requires both operands to be the same type and always produces a `bool`. There is no other way to produce a condition value.

The `else` branch is optional. `else if` is just an `else` whose body is another `if` statement, chained as deep as you like.

## while

```ember
let mut i: i64 = 0;
while (i < 10) {
    print_i64(i);
    i += 1;
}
```

The condition is checked before each iteration, including the first. If the condition is `false` on entry, the body never runs.

## do-while

```ember
let mut tries: i64 = 0;
do {
    tries += 1;
} while (tries < 3);
```

The body runs once before the condition is checked, so a `do-while` body always executes at least one time. Note the trailing semicolon after `while (cond)`: it is part of the statement's grammar and omitting it is a syntax error.

## for

```ember
for (let mut i: i64 = 0; i < 5; i += 1) {
    print_i64(i);
}
```

C-style `for` has three clauses (init, condition, step) separated by semicolons. Ember also supports `for (i in a..b)` counting loops and for-each over slices, fixed arrays, lists, array handles, and maps (`for (x in c)`, `for (i, x in c)`, `for (k, v in m)`). The index-based loop below is the manual alternative:

```ember
fn sum_all(values: i64[], count: u64) -> i64 {
    let mut total: i64 = 0;
    for (let mut i: u64 = 0; i < count; i += 1) {
        total += values[i];
    }
    return total;
}
```

Internally `for` desugars to a `while` loop: the init clause runs once before the loop, the condition is checked before every iteration, and the step clause runs after the body on every iteration that actually executed (including one that ended in `continue`, see below). The loop variable declared in the init clause is scoped to the loop, it does not leak into the surrounding block.

Any of the three clauses may be omitted (an empty condition is treated as always true), but the two semicolons are always required:

```ember
for (;;) {
    break;
}
```

### Counting loops: `for (i in a..b)`

To count over integers, write the two ends instead of the three clauses. `a..b` runs `i` from `a` up to but not including `b`; `a..=b` includes `b`:

```ember
for (i in 0..10) { total += i; }       // i = 0, 1, ... 9
for (i in 1..=4) { total += i * 10; }  // i = 1, 2, 3, 4
for (i in 0..count) { values[i] = 0; } // count is read once, before the loop starts
```

It is the same loop as `for (let mut i = a; i < b; i += 1)` and costs the same per turn; `break` and `continue` work as usual. An empty range (`5..2`, `3..3`) runs no turns. `b` is read once, so changing a variable inside the loop does not move the end. The loop variable is read-only (assigning to `i` is an error with the fix in the message). When one end is a plain number and the other is a typed variable, the number takes that type (`0..n` with an `i32` `n` gives an `i32` `i`); with two plain numbers `i` is `i64`. The ends must be integers: for floats use the C-style loop. `a..=b` never ends if `b` is the largest value of its type (a `u8` counter cannot pass 255): the compiler refuses a literal `255` there; with a variable end, use `a..b` with a wider type instead.

## switch

```ember
switch (kind) {
    case 0:
        print_string("none");
        break;
    case 1:
        print_string("player");
        break;
    case 2:
    case 3:
        print_string("npc or enemy");
        break;
    default:
        print_string("unknown");
        break;
}
```

Case labels must be constants: an integer literal (a negative one such as `case -1:` too), a character-width literal, `true` or `false`, or the name of a `const` that is a whole number (`const HALL: i64 = 3;` and `case HALL:`; of the file, the namespace or the function). A variable or a sum is not a label. A label outside the range of the switch value's type can never match and is an error (`case 300 can never match: the switch value is u8 (it holds 0 to 255)`).

One case can list several values with `|` and inclusive ranges with `..=`: `case 1 | 2:` and `case 10..=20 | 30:`. Both ends of a range are included (`0..=9` is ten values), and a negative end is written `-5..=-1`. A case that repeats a value an earlier case already handles can never run; sema reports it ("this case can never match: 5 is already handled by an earlier case") when the case uses `|` or `..=`, and prints a warning for a plain repeated value.

### Fallthrough: empty labels share, non-empty cases must end

An empty case shares the body of the next label (`case 2:` above falls into `case 3:`). A non-empty case must end in `break`, `return` or `continue`, or in an `if`/`else` (an `else if` chain too) whose every branch ends that way; anything else is the compile error `nonempty switch case must end with break, continue, or return ... implicit fallthrough is not allowed`. The example below is therefore rejected:

```ember
switch (x) {
    case 0:
        print_string("zero"); // no break: a compile error (implicit fallthrough is not allowed)
    case 1:
        print_string("one");
        break;
}
```

> **Note:** There is no fallthrough keyword. If you need shared behavior across cases, either stack the empty labels as shown above, or extract the shared logic into its own function and call it from each case.

### A switch or match whose arms all return ends the function

A `switch` with a `default` whose every case returns, a `match` with an unguarded `_` whose arms all return, and an exhaustive `match` (both values of a `bool`, or every variant of a typed enum that has a variant `0`) whose arms all return, satisfy the "every path returns" rule by themselves. No trailing `return` is needed:

```ember
fn classify(x: i64) -> i64 {
    switch (x) {
        case 0:
            return 100;
        case 1: { return 200; }
        default:
            return 999;
    }
}
```

A trailing `return 0;` after such a switch is still accepted (older code has it); it is not reported as unreachable. A case that leaves with `break`, a guarded `match` arm, a `switch` without `default` and an empty last case do not count, and the missing-return error stays. An exhaustive `match` on a typed enum whose variants start at 1 does not count either: a zeroed global of that enum has no variant, and its value would run off the end of the function.

The error says what is missing when the last statement is such a `match` or `switch`: `function 'f' not all paths return a value: the match on enum 'Dir' does not handle E, S; add the missing arms or a '_' arm` (for a number type it names the gaps, like `101..254`).

Braces round a case body are accepted: `case 1: { r = 1; break; }`.

## break and continue

`break` exits the nearest enclosing `while`, `do-while`, `for`, or `switch`. `continue` skips to the next iteration of the nearest enclosing loop (`while`, `do-while`, or `for`); it is not valid to `continue` out of a `switch` toward a loop further out unless the `switch` itself is inside that loop, in which case it continues the loop, not the switch.

Inside a `for` loop, `continue` does not jump straight back to the top of the loop, it jumps to the step clause first, then the condition check:

```ember
for (let mut i: i64 = 0; i < 5; i += 1) {
    if (i == 2) {
        continue; // still runs i += 1, then rechecks i < 5
    }
    print_i64(i);
}
```

This matters if you are used to languages where `continue` skips the step clause too, in Ember it never does, the step always runs on every iteration that reaches the bottom of the loop body or hits `continue`.

## return

```ember
fn add(a: i64, b: i64) -> i64 {
    return a + b;
}

fn log_only(msg: string) {
    print_string(msg);
    return; // bare return is fine in a void function
}
```

A void function (no `-> rettype`, or an explicit `-> void`) uses a bare `return;` with no expression, or may omit a final `return` entirely and just fall off the end of the block. A value-returning function must return a value of the declared return type on every possible path through its body, sema checks this exhaustively and rejects any function where a path exists that does not end in a `return expr;`.

## match

`match (expr) { pattern => body, ... }` picks the first arm whose pattern fits the value. There is no fallthrough. A pattern is an integer or bool literal, `_` for anything else, or a struct pattern such as `Point{x, y}`; `if cond` after a pattern makes the arm apply only when the condition holds. A `match` (or `switch`) on a typed enum or `bool` with no `_` / `default` arm that misses variants compiles, but prints a warning naming the missing variants; add the arms or a `_` arm to silence it.

```ember
fn size_word(n: i64) -> i64 {
    match (n) {
        0 => { return 10; },
        1 if n > 0 => { return 11; },
        _ => { return 12; }
    }
    return 0;
}
```

One arm can take several values and ranges. Write the values with `|` and a range as `lo..=hi`; both ends are included, so `0..=9` is ten values. A negative end is `-5..=-1`. Ranges need an integer subject; for an enum or a `bool` list the variants with `|`. A pattern must be a constant: a number, `-number`, `true`/`false`, an enum variant, or the name of a `const` that is a whole number (also as an end of a range: `0..=LAST`). A number outside the type of the matched value can never match and is an error (`pattern 300 can never match: the match value is u8 (it holds 0 to 255)`).

```ember
fn grade(score: i64) -> i64 {
    match (score) {
        90..=100 => { return 4; },
        80..=89 | 75 => { return 3; },
        0..=79 => { return 1; },
        _ => { return 0; }            // below 0 or above 100
    }
}
```

Sema checks the arms in order. A value or range that earlier arms already handle completely can never match, and is an error ("this pattern can never match: 3 is already handled by an earlier arm"); an empty range such as `9..=0` is an error too (write the smaller number first). Arms that use `|` or `..=` and leave some integers unhandled, with no `_` arm, give a warning that names the missing numbers. When the arms together handle every value of the subject's type (for example `0..=127` and `128..=255` on a `u8`), the match counts as exhaustive: if every arm returns, no trailing `return` is needed. Writing a range as `0..9` is a mistake the compiler explains: ranges in patterns always include the end, so write `0..=9`.

> **Also shipped (not documented in this guide):** `try { ... } catch (name) { ... }` / `throw expr;` in-language exceptions (see `docs/ROADMAP.md` Tier 4). This guide predates them.

## assert

`assert(cond);` and `assert(cond, "text");` check something that must be true. When the condition holds nothing happens. When it is false the program stops with a trap named `assertion failed`, followed by your text:

```ember
fn half(n: i64) -> i64 {
    assert(n % 2 == 0, "half needs an even number");
    return n / 2;
}
```

A failed `half(3)` ends the call with `assertion failed: half needs an even number`. In a debug build (`ember run --debug`, and the console) the trap also names the file, line, column and function of the assert, and the console marks that line in the editor. The condition must be a `bool` (write `assert(n != 0)`, not `assert(n)` for a number); the text is optional and must be a string literal. The trap line shows the text once (`assertion failed: half needs an even number`). An assert is a trap, not an exception: `try`/`catch` does not catch it and deferred statements do not run. It is checked in every build and costs a compare and a branch, so keep it out of the innermost loop of a cart that is close to its step budget. `assert` is a statement; if your program defines its own function called `assert`, that function is called instead.

## defer

```ember
fn demo() {
    defer print_string("first deferred, runs last");
    defer print_string("second deferred, runs first");
    print_string("body");
}
// Output order:
// body
// second deferred, runs first
// first deferred, runs last
```

`defer expr;` schedules `expr` to run when the enclosing block is exited, whether that exit happens by falling off the end of the block, by `return`, by `break`, by `continue`, or by a `throw` that leaves the block (also from a called function). Multiple `defer` statements in the same block run in LIFO order: the most recently deferred expression runs first, unwinding back to the earliest one.

```ember
fn open_and_use() -> i64 {
    defer print_string("cleanup A");
    if (true) {
        defer print_string("cleanup B");
        return 1; // prints "cleanup B" then "cleanup A" before returning
    }
    return 0;
}
```

`defer` is scoped to the block it appears in: a `defer` inside an inner `{ }` block fires when that inner block is exited (including via `return`, `break`, or `continue` out of it), not only when the whole function ends.

`defer` takes a single expression only (blocks `{ ... }` are rejected) and refuses statement-only growable-container rewrites (`m[k] = v`, `ys = xs`, `push`, `insert`, `remove`, `remove_swap`, `clear`, `reserve`). Ordinary calls, ordinary assignments, and element writes (`xs[i] = v` for an existing index) work.

> **WARNING:** `defer` does run when a `throw` leaves the block, but it does not run on a trap or abort-unwind. If the deferred cleanup is something that must happen even when the script hits a runtime trap (a failed `assert_eq_*`, a divide-by-zero, and so on), do not rely on `defer` alone, this is a deliberate v1 limitation, not an oversight. `defer` guarantees cleanup on fallthrough, `return`, `break`, `continue` and `throw`, never on a trap. Note that an out-of-bounds array or slice index **does** trap (`TrapReason::BoundsCheck`), so it is one of the cases where pending `defer`s do not run — the trap unwinds without running deferred cleanup, exactly like a divide-by-zero or a failed assertion. Indexing is bounds-checked at runtime (and at compile time for literal constant indices); see [40-expressions-operators.md](40-expressions-operators.md) §Indexing.

## Expression statements

Any expression followed by a semicolon is a valid statement on its own: function calls, assignments, and increment/decrement are the common cases.

```ember
log_u64(42);
x = y + 1;
counter += 1;
arr[i]++;
```

The expression's value (if it produces one) is discarded. This is normal for calls made for their side effects and for assignment/compound-assignment forms.

## Block scoping

Every `{ }` block opens a new scope, this applies to function bodies, `if`/`else` bodies, loop bodies, and any bare `{ }` block written on its own. A name declared inside a block (with `let`, `let mut`, or `const`) is only visible from its declaration point to the end of that block.

```ember
let x: i64 = 1;
{
    let x: i64 = 2; // shadows the outer x, allowed
    print_i64(x);   // 2
}
print_i64(x); // 1
```

Shadowing a name from an outer scope is allowed, an inner block may redeclare a name that already exists in a scope that encloses it. What is not allowed is redeclaring the same name twice in the same block:

```ember
let mut y: i64 = 0;
let y: i64 = 1; // compile error: y already declared in this block
```

Function parameters live in a scope that encloses the function body block, so a parameter name can be shadowed by a `let` inside the body the same way an outer local can be, but a parameter cannot share its name with another parameter in the same parameter list.

---

For the consolidated list of statement-related pitfalls (switch fallthrough surprises, which switch ends a function, `defer` and traps, and more), see [50-gotchas.md](50-gotchas.md).
