// console/native/pocket_sdl.hpp - SDL2 windowed frontend (the only translation unit that includes SDL).
#pragma once

#include "pocket_host.hpp"

namespace ember::pocket {

int run_sdl(const Options& opt, CartSource& current, ember::linux_market::MarketHost& market,
            bool& watchdog_armed);

}  // namespace ember::pocket
