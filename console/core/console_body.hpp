// console_body.hpp - the moving things of the block world: 48 boxes that fall, walk, swim and are stopped by the cells of the
// vox world (plan_BLOCK_GAME_FULL 2.4, 4.2). One collision rule for the player, creatures, items and falling blocks. Places are
// kept in 1/4,096 block, speeds in 1/4,096 block a tick, sizes in 1/256 block at the natives. Each tick a body is moved one axis
// at a time in the order x, z, y, and it never ends a tick inside a block or outside the world. Integer only.
#pragma once
#include <cstdint>

namespace ember::console::body {

constexpr int kMax = 48;
constexpr int kStepsUp = 1, kCareful = 2, kFloats = 4, kNoWeight = 8, kCurtain = 16, kCarried = 32;   // kCarried: running liquid pushes it
// the bits body_step returns
constexpr int kOnGround = 1, kHitX = 2, kHitZ = 4, kHitHead = 8, kWet = 16, kEyesWet = 32, kSteppedUp = 64;   // fallen quarter blocks << 8

void reset();
bool set(int64_t i, int64_t x, int64_t y, int64_t z);          // places body i (1/256 block), at rest
bool size(int64_t i, int64_t w, int64_t h, int64_t flags);     // width and height in 1/256 block
bool vel(int64_t i, int64_t vx, int64_t vy, int64_t vz);       // 1/4,096 block a tick
int64_t step(int64_t i);                                        // one tick; the bits above, or -1 for a bad body
int64_t get(int64_t i, int64_t what);                           // 0..2 place (1/256), 3..5 speed, 6 block underfoot, 7 on ground
constexpr int kStepUnits = 24;

}  // namespace ember::console::body
