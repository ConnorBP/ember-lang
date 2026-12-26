# A cache of finished machine code on the card: what it would buy and what it would cost

Status: not built, on purpose. This page is the case for and against, so that the choice is made with the dangers in view.

## What it would buy

A start compiles the cart every time: lexing, parsing, checking, lowering, code generation (about 3.1 s for Cairnlight on the handheld before the
work of this branch, less now). A cache would write the finished machine code and the tables the runtime needs beside the cart's save folder on the
first start and map them on later starts. The best case is a load of tens of milliseconds for any cart, the same on every start after the first.
That is the only way to go below what the compiler itself can reach; every other gain (the emitter, the front end) has a floor of about a second
for the biggest game.

## What it would cost, and where it can go wrong

1. A changed cart. The file on the card is the key's first half. The key must be the hash of the cart source plus everything that changes the
   output: the compiler build, the JIT level and its word list, the machine's code-generation switches, the layout of the runtime tables, the
   extensions bundled. A key that misses one of them runs old code against a new runtime: wrong answers or a crash far from the cause. It has to be
   a full hash (SHA-256) of all of it, with the build's own identifier inside the key, so that a new program never reads an old file.
2. A changed program. Every release changes the compiler and the runtime. A cache from the last release must never be read. A build identifier in the
   key is not enough if two builds share an identifier (a developer build over an installed one); the key needs the hash of the program file itself.
3. A damaged file. The card loses power in the middle of a write; the card has bad blocks (one of the handhelds' cards is faulty). A half-written
   file must be noticed: write to a temporary name, flush, rename; store a length and a checksum inside; on any mismatch throw the file away (by
   overwriting, not by trusting it) and compile. A reader that trusts a length field is a bug waiting for a damaged file.
4. Code from a file is a door. Machine code that is mapped executable from a file that anyone with access to the card can write is a way to run
   anything: a cart bought on the Market could carry a forged cache file in its save folder, or an attacker with write access to the card could place
   code that runs with the game's rights. Today the only code that runs is code our own compiler produced from a checked source. A cache breaks that
   chain unless the file is authenticated with a secret the card holder cannot read (a key kept in the program, or a per-device key in a protected
   place). A plain checksum does not help: whoever can write the file can write its checksum. On the web and on locked-down platforms, mapping
   writable-then-executable memory from a file may not be allowed at all.
5. Position and the runtime's addresses. Generated code embeds addresses of the runtime's tables and host functions, or offsets that are fixed up
   at load. A cache must store the code position-independent with its fix-up list, and apply the fix-ups itself, or it breaks as soon as the loader
   places the program elsewhere (address-space randomisation). That is a second code path that has to be correct and tested at every level.
6. A disk that fills. Cairnlight's code is several megabytes. Twenty-six games, three levels and every changed version add up on a 128 GB card, less
   on a small one. A cache needs a limit and a way to drop the oldest entries, and it must never be written while a game is playing (it stalls).
7. Testing. Every test of the compiler must also run through the cache (compile, store, load, run) and give the same result; otherwise the cache is
   an untested second implementation. The digests of all carts at all levels have to be equal for the stored and the loaded form.
8. Playing is not the same as compiling. A cache that holds code compiled at level 2 must hold the level in its key and must be dropped when a cart
   crashes and the guard moves it to level 0.

## If it is ever built

- Keep it behind a switch that is off by default for a first release; log "loaded from cache" so a bug report says which path ran.
- The key is a SHA-256 over the cart source, the program's own hash, the level word list and the platform; the file's tail holds a keyed MAC if the
  file may be written by anyone but the program.
- Never map from a file that is writable by the game's own saves directory unless it is authenticated; keep it outside the folder a cart can write.
- Do it only after the front end and emitter work is done: with the compiler at about one second for the biggest game, the cache saves one second
  once per start, and the danger list above stays for ever.

## What was done instead

The load was made faster in the places that cost nothing in safety: the emitter (same code byte for byte), and the front end's type tests (same
output, checked by the digests of every cart at every level and by the whole test suite). See TODO.md, "Loading at level 2 no slower than level 0"
and "What the player waits for".
