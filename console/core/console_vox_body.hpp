// console_vox_body.hpp - bodies made of boxes (boats, carts) drawn by the processor, a distance for every pixel (console_vox_body.cpp).
// Pure core code, no GL. The words vox_model and vox_body are in console_device.cpp; the guide's "Bodies of boxes" tells a cart's author about them.
#pragma once
#include <cstdint>

namespace ember::console::vox {

struct SpriteSink;

constexpr int kBodyModels = 8;    // models a cart can make
constexpr int kBodyBoxes = 16;    // boxes of one model
constexpr int kBodyReach = 64;    // blocks: a body farther from the eye than this is not drawn

// vox_model(m, lo, hi, tex): adds a box to model m. lo and hi pack the two corners in sixteenths of a block from the model's foot, x | y << 8 | z << 16, each part
// as sixteenths + 128 (so -128 to 127). tex packs the box's picture: the side's in bits 0..7, the top's (and bottom's) in bits 8..15, bit 16 set for a box that glows
// (drawn at full light). A seventeenth box and a model outside 0..7 are ignored. lo and hi both negative: the model forgets its boxes.
void body_model(int m, int64_t lo, int64_t hi, int64_t tex);
int body_boxes(int m);            // how many boxes the model has
void body_reset();                // a new cart: no model has a box

// vox_body(m, turn, light): draws model m at the place vox_at gave. turn: yaw | pitch << 16 | roll << 32, 4,096 to a turn (the same sign as vox_look's yaw: 0 looks along +z,
// the model's front is its +z side). light: 0 to 100, the level of a face looking up; the other faces are dimmer by their direction as a block's are.
// Every pixel of the body keeps the nearest box and goes out with its own distance: through sink.put after a test against the depth row of vox_draw, or, when a shader draws the world
// (vox_view), through sink.put_z. Boxes are cut at the eye's plane, so a body one stands in or beside is drawn right. Returns the pixels drawn; *units is what the call costs:
// 24 + 8 a box of the model + 1 a row of a box's outline + 1 a pixel looked at + 1 a pixel drawn + a sixteenth a pixel of the rectangle round the boxes (1 out of reach or with no boxes). Draws nothing without a world, before vox_draw or vox_view, and farther than kBodyReach blocks.
int64_t body_draw(int m, int64_t x, int64_t y, int64_t z, int yaw, int pitch, int roll, int light, const SpriteSink& sink, int64_t* units);

// For the tests only: 0 the normal way, 2 every row whole instead of the outline's (must give the same picture, slower), and three controls that must fail: 1 the distance of a box's middle for all its pixels, 3 the outline too narrow, 4 a box with a corner behind the eye dropped.
void body_test_mode(int mode);
int64_t body_test_stat(int which);   // 0 pixels looked at by the last draw, 1 boxes that reached the pixels, 2 pixels drawn, 3 rows of the boxes' outlines walked, 4 pixels of the rectangle round the boxes

}  // namespace ember::console::vox
