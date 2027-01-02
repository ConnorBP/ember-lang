// console_blob.hpp - big saves for carts that need them (plan_BLOCK_GAME_FULL 2.2, 4.4): sixteen slots of up to 128 KB a cart, handed
// to the host as bytes. The core only keeps the latest bytes of each slot and a state; the host stores them (two copies, a
// checksum, its own thread or IndexedDB) and says when they are safe. Nothing here touches a file.
//
// The cart: blob_save(data, slot + 16 * length) -> the save number or 0, blob_load(dst, slot) -> the stored length (0 none,
// minus the length if dst is too small), blob_info(slot, 0 state | 1 length | 2 the number of the stored save).
// States: 0 none, 1 writing, 2 stored, 3 failed, 4 damaged (both copies bad: the host will not overwrite them).
// The host: provide() bytes at cart start, take what is pending after each tick, done() when a write is safe or failed.
//
// A game that is being closed (leaving) is asked to save, so what it holds at that moment goes over what is stored. Two rules keep a stored save from a game that never looked at it
// (one that is closed in its menu): the host asks only when asks() says so, and a blob_save made while leaving() is 1 into a slot whose stored save the run has neither loaded
// (blob_load gave its bytes) nor replaced before is refused (0), slot by slot: a game may have loaded its settings and not its world.
#pragma once
#include <cstdint>

namespace ember::console::blob {

constexpr int kSlots = 16;   // (slots 0 to 3 were the first four; the cart names one in the low four bits of blob_save's second argument)
constexpr int kMaxBytes = 131072;

// One moment for the save (console_vox_region.cpp): while an endless world is in play, a blob_save makes the changed regions of the world safe first; the blob is handed to the host
// (pending) only when they are, and until then blob_info says 1 (writing). The world's core installs the two functions when a host takes the regions: `ask` gives the number of the moment
// a save made now waits for (0: none), `done` the number of the newest moment that is over.
void set_moment_hooks(uint64_t (*ask)(), uint64_t (*done)());
void reset();                                            // a cart is loaded: all slots empty, nothing pending
// cart side
int64_t save(const uint8_t* data, int64_t data_len, int64_t arg, int64_t* units);
int64_t load(uint8_t* dst, int64_t dst_len, int64_t slot, int64_t* units);
int64_t info(int64_t slot, int64_t what);
// host side
uint8_t* buffer(int slot);                               // kMaxBytes of room: the host writes stored bytes here, then provide()
void provide(int slot, int len, int state, int counter);
bool pending(int slot);
const uint8_t* data(int slot);
int length(int slot);
int counter(int slot);
void taken(int slot);                                    // the host has the bytes (copied or being written)
void done(int slot, int counter, bool ok);
bool used();                                             // the cart has called blob_save in this run
bool asks();                                             // the cart may be asked to save when it is closed: it has saved in this run, or blob_load has given it bytes, or no slot holds a stored save
bool first_empty();                                      // true the first time in a run: a save of length 0 is worth a line in the log
int take_kept();                                         // a slot whose stored save was kept from a blob_save at leaving, each once (the log says so), or -1
// device facts for the cart
void set_leaving(bool on);
bool leaving();
void set_pad_caps(int64_t bits);
int64_t pad_caps();

}  // namespace ember::console::blob
