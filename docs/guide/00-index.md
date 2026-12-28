# Ember Developer Guide

> **NOTE (2026-12):** this guide covers Ember **v1.0.0** language syntax and
> the Ember Pocket console (`40-console/`). Some `20-api/` and `30-examples/`
> pages still show **host-specific** natives (`print_str`/`print_f32`/
> `print_string`/`assert_eq_*`/`str_compare`/`str_length`/`aim_atan2`/`clamp`)
> rather than the standard `io`/`string`/`math` extensions (`print`/`println`/
> `print_i64`/`print_f64`/`read_line`, `dir_*`, `exec`/`spawn`, `string_*`,
> `math` 47 natives). The three `30-examples/*.md` walkthroughs are illustrative
> (real scripts live in `examples/scripts/`, e.g. `fib.ember`).
>
> For full reference specs, see `docs/spec/` (`TYPE_SYSTEM.md`,
> `COMPILER_PIPELINE.md`, `CODEGEN_SPEC.md`, `CODEGEN_SPEC_ARM64.md`,
> `SAFETY_AND_SANDBOX.md`, `BINDING_API.md`, `MEMORY_AND_GC.md`), `README.md`,
> `extensions/README.md`, and `AGENTS.md`.

Ember is a small, statically-typed scripting language that compiles to native code for embedding in host applications. It gives you fast, checked, near-native execution with a syntax deliberately kept close to C-family languages, plus a standard extension API surface (printing, assertions, string handling, math and vector types, arrays, and more) that every Ember host can expose into a running script.

> **NOTE:** This guide is for people writing `.ember` scripts against *any* host application that embeds Ember. It documents the language itself and the standard extension API that ships with Ember. It does not cover the Ember compiler internals, code generation, or how to embed the Ember toolchain into a new host application. Host-specific natives (a particular host's drawing, memory access, UI widgets, and so on) are documented by that host, not here.

## Who This Is For

If you are opening a `.ember` file, writing a script that calls the standard `io`/`string`/`math`/`array` natives, or wiring up an `@entry` or `@on_tick` handler, this documentation is for you. It assumes you can already read C-like code. It does not assume you know anything about how Ember is implemented.

## How the Guide Is Organized

The guide has four sections, meant to be used in different ways.

### Language Reference

The rules of the language itself: types, declarations, statements, operators, and the sharp edges worth knowing about before you hit them. Start with types, since almost everything else (function signatures, struct layout, casts, indexing) is stated in terms of them.

- [Types](10-language/10-types.md)
- [Declarations](10-language/20-declarations.md)
- [Statements](10-language/30-statements.md)
- [Expressions and Operators](10-language/40-expressions-operators.md)
- [Gotchas](10-language/50-gotchas.md)

### API Reference

The standard extension natives every Ember host can expose to a running script: I/O and debug printing, assertions, string handling, math and vector types, and arrays. Each page documents one functional area. Start at the overview to see how the surface is organized. (Your host may expose additional, host-specific natives on top of these; see your host's documentation for those.)

- [API Overview](20-api/00-overview.md)

### Examples & Console

Complete, illustrative `.ember` walkthroughs and the Ember Pocket retro console reference.

- [Fibonacci](30-examples/10-fibonacci.md)
- [Vector Math](30-examples/20-vector-math.md)
- [Bubble Sort](30-examples/50-bubble-sort.md)
- [Ember Pocket retro console (carts, natives, live editing)](40-console/00-ember-pocket.md)
- [Dynamic Audio](40-console/10-dynamic-audio.md)

## Reading Order

New to Ember: read the Language Reference in order, skim the API Overview, then read the Fibonacci example end to end.

Already comfortable with the language: jump straight to the API Reference section you need, and treat the Examples as recipes.
