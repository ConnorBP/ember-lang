// console_vox_sun.hpp - PROTOTYPE of the sun map
#pragma once
#include <cstdint>
namespace ember::console::vox {
constexpr int kSunLines = 2;          // lines a block, across the sun's direction
constexpr float kSunSoft = 6.0f;      // how fast light goes to shadow with height
constexpr float kSunSharp = 4.0f;     // ... and between two lines
void sun_column(int x, int z, const uint8_t* cells, int sy);
void sun_reset();
void sun_want(float x, float y, float z);
int sun_front();
const float* sun_params();
const uint32_t* sun_data(int buf);
bool sun_take(int buf, int* row, int* rows);
double sun_ms(bool reset);
float sunlit(const float* at, const float* n);
}
