// console_vox_sun.hpp - the sun map: what stands between a place and the light that throws shadows (docs/guide/40-console/20-gpu-shaders.md 5g).
// Pure core code, no GL. For every row of blocks across the light's main axis (counted towards the light) and for two lines a block, it holds the height up to
// which the line is in shadow where it leaves the row on the light's side, and one band above that (a crown, an arch). A shader reads it with vox_sunlit.
// The map is swept in slices (a few rows a tick, in a buffer of three: one shown, one worked on, one resting). The GLSL twin of sunlit() is e_vox_sunlit (shader_glsl.cpp).
#pragma once
#include <cstdint>
namespace ember::console::vox {
constexpr int kSunLines = 2;          // lines a block, across the light's direction
constexpr float kSunSoft = 4.0f;      // how fast light goes to shadow with height (over a quarter of a block; 3 is softer still, but more than 3% of the points then differ from the exact ray)
constexpr float kSunSharp = 2.0f;     // ... and between two lines (over a quarter of a block)
constexpr float kSunMaxRise = 48.0f;   // the most a line climbs a row (a light within 1.2 degrees of the zenith is taken as one at 1.2): the 16 bit heights of the sweep have room for it
constexpr int kSunRows = 256;         // rows of a map (at most 256 blocks along the light's axis)
constexpr int kSunWidth = 256 * kSunLines;   // texels of a row (R32UI): line id modulo 512, even lines in 0..255, odd lines in 256..511
constexpr int kSunSlicesJump = 2, kSunSlicesLand = 8, kSunSlicesSun = 16;   // ticks a sweep takes: the light jumped (a sleep, a load, the first map), the land changed, only the light moved

// What a shade call keeps of the map: the 9 floats (0 on, 1 axis (0 x, 1 z), 2 step (+1 -1), 3 offset, 4 sideways step a row, 5 climb a row, 6 rows, 7 8 the call's home minus the home the map
// was swept from, x and z; 0 in a world with edges) and the buffer (-1: no map, the answer of vox_sunlit is 1).
struct SunView { float p[9]; int buf; };

void sun_column(int x, int z, const uint8_t* cells, int sy);   // the column (x, z) changed (heights_sync calls it)
void sun_flags_changed();                                       // a block became or stopped being a liquid or a plant: every column is read again
void sun_reset();                                               // a new world
int sun_want(float x, float y, float z);                        // vox_sun: the direction towards the light; works one slice of the sweep; 1 once a map is ready
int sun_front();                                                // the buffer shown (-1 none)
SunView sun_view();                                             // the live map, as a shade call keeps it
void sun_set_view(const SunView* v);                            // the call being worked out on the processor (null: the live map)
const uint32_t* sun_data(int buf);                              // kSunRows x kSunWidth texels
int sun_rows(int buf, int which);                               // the rows of the buffer the chip does not have: 0 the first, 1 how many
void sun_sent(int buf);                                         // the host has them
void sun_resend();                                              // the host lost its textures: every row of every buffer again
double sun_ms(bool reset);                                      // the mean time of a sweep in ms (processor), since the last reset
void sun_test_knob(int v);                                      // tests only: 1 sweep from the wrong side, 2 no bands, 4 lines read one off, 8 no restart of a sweep for a change; 0 off
int sun_state(int which);                                       // tests: 0 the shown buffer, 1 the next row of the sweep (-1 none), 2 its slices, 3 sweeps completed, 4 the map is the one of the wanted direction and of the land as it is
float sunlit(const float* at, const float* n);                  // 1 lit, 0 shade, soft edges; 1 without a map (the GLSL's e_vox_sunlit)
}
