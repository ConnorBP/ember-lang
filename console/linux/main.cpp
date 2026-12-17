// console/linux/main.cpp - thin Linux entry point of the native Ember Pocket runtime.
//
// The runtime itself lives in console/native/: pocket_host.* (SDL-free: CLI, cart resolution,
// saves, market, headless run) and pocket_sdl.* (the SDL2 windowed frontend, linked only when
// SDL2 is found and the build is not headless-only). This file only injects the windowed
// frontend into pocket_main().

#include "pocket_host.hpp"
#ifdef EMBER_POCKET_SDL2
#include "pocket_sdl.hpp"
#endif

int main(int argc, char** argv) {
    ember::pocket::PlatformDefaults defaults;
#ifdef EMBER_POCKET_SDL2
    defaults.run_windowed = &ember::pocket::run_sdl;
#endif
    // The Linux ARM handheld build defaults to the handheld border (the screen keeps the largest integer
    // scale); desktop Linux (and the future Windows/macOS/iOS frontends) default to the full phone shell.
#if defined(__linux__) && defined(__aarch64__)
    defaults.border = ember::shell::Border::Handheld;
#else
    defaults.border = ember::shell::Border::Full;
#endif
    defaults.display = "soft";   // the web default look on every platform, the handheld included
    return ember::pocket::pocket_main(argc, argv, defaults);
}
