// console_land.hpp - the author's land rule of an endless block world: `@land fn(x0: i64, z0: i64)`, called by the console for the piece of 16 x 16
// columns whose first column is (x0, z0) (docs/guide/40-console/00-ember-pocket.md "Endless worlds"). Compile time: the function is checked and a
// driver without parameters is appended (the way a @shader gets its pixel), because the three back ends and the web module call a function without
// arguments. Run time: console_runtime.cpp calls the driver for each piece vox::land_pump asks for.
#pragma once
#include <string>
#include <unordered_map>

#include "ast.hpp"
#include "sema.hpp"

namespace ember::console {

struct LandPrep {
    bool active = false;   // the cart has a @land function
    std::string name;
    bool wake_active = false;   // the cart has a @wake function: `@wake fn(id: i64, kind: i64, slept: i64)`, called once for each thing that wakes with its piece
    std::string wake_name;
    bool far_active = false;   // the cart has a @far function: `@far fn(x: i64, z: i64) -> i64` returns far(height, block) for the block (x, z) in the middle of a cell of the far map
    std::string far_name;
    int newest = 1;   // the newest rule the cart knows: `@land(2) fn land(x0, z0, rule)`; a region built in under an older rule keeps it (console_vox_region.hpp). 1 without a number.
    bool land_rule_param = false, far_rule_param = false;   // the function takes the rule as its last parameter
};
// Finds the @land function. Returns false and fills `err` (and the place) when it is more than one, or has the wrong shape.
bool land_prepare(Program& prog, LandPrep& prep, std::string* err, uint32_t* line, uint32_t* col);
// The two hidden natives the driver reads the piece from: __land_x(), __land_z().
void register_land_natives(std::unordered_map<std::string, NativeSig>& m);
// The thing the wake driver is calling for (set by the runtime before the call; the hidden natives __wake_id(), __wake_kind(), __wake_slept() read it).
void wake_current_set(int64_t id, int64_t kind, int64_t slept);
// The rule the piece (or far cell) being made is to be made with (the hidden natives __land_rule(), __far_rule() read it).
extern const char* const kWakeDriverName;
extern const char* const kLandDriverName;
extern const char* const kFarDriverName;

}  // namespace ember::console
