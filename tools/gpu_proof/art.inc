// The 8x8 textures and block looks of the block spike (branch feat/block-game-spike, tl_art_fire.ember), copied by a script.
#pragma once
#include <cstdint>
constexpr int kTiles = 15;
static const char* const kArt[kTiles] = {
    "5565555555455565555555456555555545556555555545555555555656555554",  // 0 turf_top
    "665666565555555545445454999999999a99889999999999988999a999999999",  // 1 turf_side
    "999988899a9999999999999988999aa99999999999aa99989999999998899999",  // 2 loam
    "4444444443334454444434444444433334444444445444444444333444444444",  // 3 slate
    "dddddddddccddddddddccddddddddccdddddddddddeddddddddeeddddddddddd",  // 4 sand
    "fffffffff66fffffffffffffffffffffffff666fffffffffffffffff6ffffff6",  // 5 water
    "4344543443444434494454344444449434444344345443443454494443444434",  // 6 bark
    "bbbbbbbbbccccccbbc4444cbbc4aa4cbbc4aa4cbbc4444cbbccccccbbbbbbbbb",  // 7 rings
    "baaabaaaaaa9aaa9aa9baa9ba9aaa9aabaaabaaaaaa9aaa99baa9baaaa9aaa9a",  // 8 leaf
    "4444444444cc44444ceec44444cc4333344444c444544cec444433c444444444",  // 9 vein
    "6666666455555554555555544444444466646666555455555554555544444444",  // 10 brick
    "6666666665555554655555546554455465544554655555546555555464444444",  // 11 slab
    "4433444443663444444444444444443334444366444444444443344444444444",  // 12 moss
    "646646664444444434433443933993399a99889999999999988999a999999999",  // 13 moss_side
    "8dddddd8d8deed8ddd8ee8dddee88eeddee88eeddd8ee8ddd8deed8d8dddddd8",  // 14 lamp
};
struct Blk { int id, top, side, bottom, emit; };
static const Blk kBlk[] = {
    {1, 0, 1, 2, 0},
    {2, 2, 2, 2, 0},
    {3, 3, 3, 3, 0},
    {4, 4, 4, 4, 0},
    {5, 5, 5, 5, 0},
    {6, 7, 6, 7, 0},
    {7, 8, 8, 8, 0},
    {8, 9, 9, 9, 0},
    {9, 11, 10, 11, 0},
    {10, 14, 14, 14, 14},
    {11, 12, 13, 2, 0},
};
