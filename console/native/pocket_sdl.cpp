// console/native/pocket_sdl.cpp - SDL2 windowed frontend of the native Ember Pocket runtime.
// Moved verbatim from console/linux/main.cpp (GA-POCKET-01).

#include "pocket_sdl.hpp"

#include "ember_console.hpp"
#include "console_catalog.hpp"
#include "lit.hpp"
#include "market_client.hpp"
#include "save_format.hpp"
#include "shell_raster.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include <SDL.h>

namespace fs = std::filesystem;

namespace ember::pocket {

// ---- Polyphonic chiptune audio synth (8 voices, matches web/console/audio.js) ----
struct Voice {
    bool active = false;
    bool is_music = false;
    int wave = 0;           // 0=square, 1=pulse(25%), 2=triangle, 3=saw, 4=noise
    double f0 = 440.0;
    double f1 = 440.0;
    double phase = 0.0;
    double elapsed = 0.0;
    double duration = 0.1;
    double peak = 0.15;
    uint32_t lfsr = 0xACE1u;
    uint64_t born = 0;
};

struct AudioSynth {
    static constexpr int kSampleRate = 44100;
    static constexpr int kMaxVoices = 8;

    std::mutex mtx;
    Voice voices[kMaxVoices];
    uint64_t seq = 0;
    SDL_AudioDeviceID dev = 0;
    std::atomic<bool> muted{false};

    bool init() {
        SDL_AudioSpec want{};
        want.freq = kSampleRate;
        want.format = AUDIO_F32SYS;
        want.channels = 1;
        want.samples = 512;
        want.callback = &AudioSynth::sdl_callback;
        want.userdata = this;
        dev = SDL_OpenAudioDevice(nullptr, 0, &want, nullptr, 0);
        if (dev == 0) return false;
        SDL_PauseAudioDevice(dev, 0);
        return true;
    }

    void shutdown() {
        if (dev != 0) {
            SDL_CloseAudioDevice(dev);
            dev = 0;
        }
    }

    void clear_voices() {
        std::lock_guard<std::mutex> lock(mtx);
        for (int i = 0; i < kMaxVoices; ++i) voices[i].active = false;
    }

    void queue_events(const int32_t* aq, int count, int music_from) {
        if (!aq || count <= 0 || dev == 0 || muted.load(std::memory_order_relaxed)) return;
        std::lock_guard<std::mutex> lock(mtx);
        for (int i = 0; i < count; ++i) {
            const int32_t* e = aq + i * ember::console::kAudioFields;
            const int wave = e[0];
            const double f0 = double(std::clamp(int(e[1]), 20, 20000));
            const double f1 = double(std::clamp(int(e[2]), 20, 20000));
            const double dur = double(std::clamp(int(e[3]), 1, 2000)) / 1000.0;
            const int vol = std::clamp(int(e[4]), 0, 15);
            const bool is_music = (i >= music_from);
            if (vol <= 0) continue;

            // Find free slot; otherwise steal oldest music voice, else oldest voice.
            int slot = -1;
            for (int v = 0; v < kMaxVoices; ++v) {
                if (!voices[v].active) { slot = v; break; }
            }
            if (slot < 0) {
                int oldest_music = -1, oldest_any = 0;
                for (int v = 0; v < kMaxVoices; ++v) {
                    if (voices[v].born < voices[oldest_any].born) oldest_any = v;
                    if (voices[v].is_music) {
                        if (oldest_music < 0 || voices[v].born < voices[oldest_music].born) {
                            oldest_music = v;
                        }
                    }
                }
                slot = (oldest_music >= 0) ? oldest_music : oldest_any;
            }

            Voice& dst = voices[slot];
            dst.active = true;
            dst.is_music = is_music;
            dst.wave = wave;
            dst.f0 = f0;
            dst.f1 = f1;
            dst.phase = 0.0;
            dst.elapsed = 0.0;
            dst.duration = dur;
            dst.peak = (double(vol) / 15.0) * 0.18;
            dst.lfsr = 0xACE1u ^ uint32_t(++seq * 2654435761u);
            if (dst.lfsr == 0) dst.lfsr = 0xACE1u;
            dst.born = seq;
        }
    }

    static void sdl_callback(void* userdata, Uint8* stream, int len) {
        if (!userdata || !stream || len <= 0) return;
        auto* self = static_cast<AudioSynth*>(userdata);
        auto* out = reinterpret_cast<float*>(stream);
        const int nsamples = len / int(sizeof(float));
        std::memset(out, 0, size_t(len));
        if (self->muted.load(std::memory_order_relaxed)) return;

        std::lock_guard<std::mutex> lock(self->mtx);
        const double dt = 1.0 / double(kSampleRate);
        for (int i = 0; i < nsamples; ++i) {
            double mix = 0.0;
            for (int v = 0; v < kMaxVoices; ++v) {
                Voice& vc = self->voices[v];
                if (!vc.active) continue;
                if (vc.elapsed >= vc.duration) {
                    vc.active = false;
                    continue;
                }
                const double u = vc.elapsed / vc.duration;
                const double freq = (vc.f0 == vc.f1)
                    ? vc.f0
                    : vc.f0 * std::pow(vc.f1 / vc.f0, u);
                vc.phase += freq * dt;
                if (vc.phase >= 1.0) vc.phase -= std::floor(vc.phase);

                double sample = 0.0;
                switch (vc.wave) {
                    case 1:  // 25% pulse
                        sample = (vc.phase < 0.25) ? 1.0 : -1.0;
                        break;
                    case 2:  // triangle
                        sample = 1.0 - 4.0 * std::fabs(vc.phase - 0.5);
                        break;
                    case 3:  // sawtooth
                        sample = 2.0 * vc.phase - 1.0;
                        break;
                    case 4:  // white noise (LFSR stepped with freq)
                        if (vc.phase < freq * dt * 2.0) {
                            uint32_t bit = ((vc.lfsr >> 0) ^ (vc.lfsr >> 2) ^
                                            (vc.lfsr >> 3) ^ (vc.lfsr >> 5)) & 1u;
                            vc.lfsr = (vc.lfsr >> 1) | (bit << 15);
                        }
                        sample = (vc.lfsr & 1u) ? 0.8 : -0.8;
                        break;
                    default: // 0: 50% square
                        sample = (vc.phase < 0.5) ? 1.0 : -1.0;
                        break;
                }

                // Envelope: 3ms attack, sustain to 70%, release to 100%.
                double env = 1.0;
                if (vc.elapsed < 0.003) {
                    env = vc.elapsed / 0.003;
                } else if (u > 0.7) {
                    env = (1.0 - u) / 0.3;
                }
                mix += sample * vc.peak * env;
                vc.elapsed += dt;
            }
            // Soft clip.
            if (mix > 0.95) mix = 0.95;
            if (mix < -0.95) mix = -0.95;
            out[i] = float(mix);
        }
    }
};

struct InputState {
    SDL_GameController* controller = nullptr;
    SDL_Joystick* joystick = nullptr;
    int key_bits = 0;

    void open_first_pad() {
        close_pad();
        const int n = SDL_NumJoysticks();
        for (int i = 0; i < n; ++i) {
            if (SDL_IsGameController(i)) {
                controller = SDL_GameControllerOpen(i);
                if (controller) return;
            }
        }
        if (n > 0) joystick = SDL_JoystickOpen(0);
    }

    void close_pad() {
        if (controller) {
            SDL_GameControllerClose(controller);
            controller = nullptr;
        }
        if (joystick) {
            SDL_JoystickClose(joystick);
            joystick = nullptr;
        }
    }

    void handle_key(SDL_Scancode sc, bool down) {
        int bit = 0;
        switch (sc) {
            case SDL_SCANCODE_LEFT:   case SDL_SCANCODE_A: bit = kBtnLeft;   break;
            case SDL_SCANCODE_RIGHT:  case SDL_SCANCODE_D: bit = kBtnRight;  break;
            case SDL_SCANCODE_UP:     case SDL_SCANCODE_W: bit = kBtnUp;     break;
            case SDL_SCANCODE_DOWN:   case SDL_SCANCODE_S: bit = kBtnDown;   break;
            case SDL_SCANCODE_Z:      case SDL_SCANCODE_J:
            case SDL_SCANCODE_SPACE:                       bit = kBtnA;      break;
            case SDL_SCANCODE_X:      case SDL_SCANCODE_K: bit = kBtnB;      break;
            case SDL_SCANCODE_RETURN:                      bit = kBtnStart;  break;
            case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: bit = kBtnSelect; break;
            default: break;
        }
        if (bit) {
            if (down) key_bits |= bit;
            else key_bits &= ~bit;
        }
    }

    int poll_buttons() const {
        int bits = key_bits;
        constexpr int16_t kDeadzone = 12000;
        if (controller) {
            if (SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_DPAD_LEFT))  bits |= kBtnLeft;
            if (SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) bits |= kBtnRight;
            if (SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_DPAD_UP))    bits |= kBtnUp;
            if (SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_DPAD_DOWN))  bits |= kBtnDown;
            if (SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_A))          bits |= kBtnA;
            if (SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_B))          bits |= kBtnB;
            if (SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_START))      bits |= kBtnStart;
            if (SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_BACK))       bits |= kBtnSelect;

            int16_t lx = SDL_GameControllerGetAxis(controller, SDL_CONTROLLER_AXIS_LEFTX);
            int16_t ly = SDL_GameControllerGetAxis(controller, SDL_CONTROLLER_AXIS_LEFTY);
            if (lx < -kDeadzone) bits |= kBtnLeft;
            if (lx >  kDeadzone) bits |= kBtnRight;
            if (ly < -kDeadzone) bits |= kBtnUp;
            if (ly >  kDeadzone) bits |= kBtnDown;
        } else if (joystick) {
            Uint8 hat = SDL_JoystickGetHat(joystick, 0);
            if (hat & SDL_HAT_LEFT)  bits |= kBtnLeft;
            if (hat & SDL_HAT_RIGHT) bits |= kBtnRight;
            if (hat & SDL_HAT_UP)    bits |= kBtnUp;
            if (hat & SDL_HAT_DOWN)  bits |= kBtnDown;
            if (SDL_JoystickGetButton(joystick, 0)) bits |= kBtnA;
            if (SDL_JoystickGetButton(joystick, 1)) bits |= kBtnB;
            if (SDL_JoystickGetButton(joystick, 7)) bits |= kBtnStart;
            if (SDL_JoystickGetButton(joystick, 6)) bits |= kBtnSelect;
            int16_t ax = SDL_JoystickGetAxis(joystick, 0);
            int16_t ay = SDL_JoystickGetAxis(joystick, 1);
            if (ax < -kDeadzone) bits |= kBtnLeft;
            if (ax >  kDeadzone) bits |= kBtnRight;
            if (ay < -kDeadzone) bits |= kBtnUp;
            if (ay >  kDeadzone) bits |= kBtnDown;
        }
        return bits;
    }
    bool poll_guide() const {
        if (controller && SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_GUIDE)) {
            return true;
        }
        return false;
    }
};

int run_sdl(const Options& opt, CartSource& current, ember::linux_market::MarketHost& market, bool& watchdog_armed) {
    std::map<int, int> script;
    if (!parse_input_spec(opt.input_spec, script)) {
        std::fprintf(stderr, "error: invalid --input specification '%s'\n", opt.input_spec.c_str());
        return 2;
    }

    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    Uint32 init_flags = SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK;
    if (!opt.no_audio) init_flags |= SDL_INIT_AUDIO;
    if (SDL_Init(init_flags) != 0) {
        std::fprintf(stderr, "error: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    install_signal_handlers();

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");

    // Full without an explicit size: the largest of 4x/3x/2x whose shell fits the usable desktop, else 2x.
    int full_k = 2;
    {
        SDL_Rect usable{};
        if (SDL_GetDisplayUsableBounds(0, &usable) == 0) {
            for (int k : {4, 3, 2}) {
                const ember::shell::WindowSize ws = ember::shell::full_window_for_scale(k);
                if (ws.w <= usable.w && ws.h <= usable.h) { full_k = k; break; }
            }
        }
    }
    const ember::shell::WindowSize init_size = initial_window_size(opt, full_k);
    const int init_w = init_size.w;
    const int init_h = init_size.h;
    Uint32 win_flags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE;
    if (opt.fullscreen) win_flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;

    SDL_Window* win = SDL_CreateWindow("Ember Pocket",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, init_w, init_h, win_flags);
    if (!win) {
        std::fprintf(stderr, "error: SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    bool is_fullscreen = opt.fullscreen;

    SDL_Renderer* ren = SDL_CreateRenderer(win, -1,
        SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren) {
        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!ren) {
        std::fprintf(stderr, "error: SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }

    const int fb_w = ec_width();
    const int fb_h = ec_height();
    SDL_Texture* tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888,
        SDL_TEXTUREACCESS_STREAMING, fb_w, fb_h);
    if (!tex) {
        std::fprintf(stderr, "error: SDL_CreateTexture failed: %s\n", SDL_GetError());
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }

    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_NONE);

    AudioSynth synth;
    if (!opt.no_audio && !synth.init() && !opt.quiet) {
        std::fprintf(stderr, "warning: SDL audio unavailable (%s); continuing muted\n",
                     SDL_GetError());
    }

    InputState input;
    input.open_first_pad();

    std::vector<uint32_t> rgba(size_t(fb_w) * size_t(fb_h));

    // ---- Border: a window-sized streaming texture (re-rasterised on relayout, controls band only on a pressed change) ----
    namespace sh = ember::shell;
    sh::ShellLayout lay;
    int lay_w = -1, lay_h = -1;
    std::vector<uint32_t> border_buf;
    SDL_Texture* tex_border = nullptr;
    sh::State border_state;
    int last_buttons = 0;
    bool warned_border_tex = false;
    sh::PointerSet ps;  // mouse (id -1) and fingers; acts in full mode only
    bool hints_on = (SDL_GetNumTouchDevices() == 0);
    border_state.hints_on = hints_on;
    std::vector<PointerEvent> pointer_events;
    if (!parse_pointer_script(opt.pointer_script, pointer_events)) {
        std::fprintf(stderr, "error: invalid --pointer-script specification '%s'\n", opt.pointer_script.c_str());
        SDL_DestroyTexture(tex);
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 2;
    }
    size_t next_pointer_event = 0;

    auto update_cursor = [&]() {
        SDL_ShowCursor((is_fullscreen && lay.mode != sh::Mode::Full) ? SDL_DISABLE : SDL_ENABLE);
    };
    auto relayout = [&](int w, int h) {
        lay_w = w; lay_h = h;
        ps.clear();
        if (tex_border) { SDL_DestroyTexture(tex_border); tex_border = nullptr; }
        lay = sh::layout_shell(opt.border, w, h, opt.fit_scale);
        if (lay.mode != sh::Mode::Bare) {
            tex_border = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, w, h);
            if (tex_border) SDL_SetTextureBlendMode(tex_border, SDL_BLENDMODE_NONE);
            if (!tex_border) {
                if (!warned_border_tex && !opt.quiet) {
                    std::fprintf(stderr, "warning: border texture unavailable (%s); drawing the bare screen\n", SDL_GetError());
                }
                warned_border_tex = true;
                lay = sh::layout_bare(opt.border, w, h, opt.fit_scale);  // Bare (same viewport as without a border) until the next relayout
            } else {
                border_buf.assign(size_t(w) * size_t(h), 0u);
                sh::Canvas cv = sh::make_canvas(border_buf.data(), w, h);
                border_state.pressed_bits = last_buttons;
                border_state.hints_on = hints_on;
                border_state.menu_down = ps.menu_held();
                sh::draw_border(lay, sh::spec::kPaletteDark, border_state, cv);
                SDL_UpdateTexture(tex_border, nullptr, border_buf.data(), w * int(sizeof(uint32_t)));
            }
        }
        update_cursor();
    };
    auto render_frame = [&](bool present) {
        SDL_SetRenderDrawColor(ren, 11, 14, 20, 255);
        SDL_RenderClear(ren);
        if (tex_border && lay.mode != sh::Mode::Bare) SDL_RenderCopy(ren, tex_border, nullptr, nullptr);
        SDL_Rect dst{lay.screen.x, lay.screen.y, lay.screen.w, lay.screen.h};
        SDL_RenderCopy(ren, tex, nullptr, &dst);
        if (present) SDL_RenderPresent(ren);
    };
    bool running = true;
    int chord_ticks = 0;
    bool wait_chord_release = false;
    int total_ticks = 0;
    int launch_count = 0;
    int scripted_buttons = 0;
    int exit_code = 0;

    const double tick_sec = 1.0 / double(kTargetFps);
    const uint64_t raw_freq = SDL_GetPerformanceFrequency();
    const double freq = (raw_freq > 0) ? double(raw_freq) : 1000000.0;
    uint64_t prev_counter = SDL_GetPerformanceCounter();
    double accum = 0.0;

    bool request_menu_return = false;
    // One handler serves the poll loop and --pointer-script (which feeds it synthetic mouse events).
    auto handle_event = [&](const SDL_Event& ev) {
        // Window pixels -> renderer output pixels (HiDPI-safe).
        auto out_pos = [&](int wx, int wy, int& ox, int& oy) {
            int ww = 0, wh = 0, ow = 0, oh = 0;
            SDL_GetWindowSize(win, &ww, &wh);
            SDL_GetRendererOutputSize(ren, &ow, &oh);
            ox = sh::window_to_output(wx, ww, ow);
            oy = sh::window_to_output(wy, wh, oh);
        };
        auto pointer_down = [&](int64_t id, int ox, int oy) {
            if (lay.mode != sh::Mode::Full) return;
            if (ps.down(lay, id, ox, oy)) hints_on = !hints_on;
        };
        auto pointer_move = [&](int64_t id, int ox, int oy) {
            if (lay.mode == sh::Mode::Full) ps.move(lay, id, ox, oy);
        };
        switch (ev.type) {
            case SDL_QUIT:
                running = false;
                break;
            case SDL_WINDOWEVENT:
                if (ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                    input.key_bits = 0;
                    ps.clear();
                }
                break;
            case SDL_KEYDOWN:
                if (!ev.key.repeat) {
                    if (ev.key.keysym.scancode == SDL_SCANCODE_ESCAPE) {
                        running = false;
                    } else if (ev.key.keysym.scancode == SDL_SCANCODE_F1) {
                        request_menu_return = true;
                    } else if (ev.key.keysym.scancode == SDL_SCANCODE_F11) {
                        Uint32 f = SDL_GetWindowFlags(win);
                        const bool now_fs = (f & SDL_WINDOW_FULLSCREEN_DESKTOP) == 0;
                        SDL_SetWindowFullscreen(win, now_fs ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
                        is_fullscreen = now_fs;
                        update_cursor();
                    } else if (ev.key.keysym.scancode == SDL_SCANCODE_M) {
                        synth.muted.store(!synth.muted.load(std::memory_order_relaxed),
                                          std::memory_order_relaxed);
                    } else {
                        input.handle_key(ev.key.keysym.scancode, true);
                    }
                }
                break;
            case SDL_KEYUP:
                input.handle_key(ev.key.keysym.scancode, false);
                break;
            case SDL_CONTROLLERDEVICEADDED:
                if (!input.controller) input.open_first_pad();
                break;
            case SDL_JOYDEVICEADDED:
                if (!input.controller && !input.joystick) input.open_first_pad();
                break;
            case SDL_CONTROLLERDEVICEREMOVED:
            case SDL_JOYDEVICEREMOVED:
                input.open_first_pad();
                break;
            case SDL_MOUSEBUTTONDOWN:
                if (ev.button.which != SDL_TOUCH_MOUSEID && ev.button.button == SDL_BUTTON_LEFT) {
                    int ox, oy;
                    out_pos(ev.button.x, ev.button.y, ox, oy);
                    pointer_down(-1, ox, oy);
                }
                break;
            case SDL_MOUSEBUTTONUP:
                if (ev.button.which != SDL_TOUCH_MOUSEID && ev.button.button == SDL_BUTTON_LEFT) ps.up(-1);
                break;
            case SDL_MOUSEMOTION:
                if (ev.motion.which != SDL_TOUCH_MOUSEID) {
                    if ((ev.motion.state & SDL_BUTTON_LMASK) == 0) {
                        ps.up(-1);  // the button went up outside the window; motion alone never presses
                    } else {
                        int ox, oy;
                        out_pos(ev.motion.x, ev.motion.y, ox, oy);
                        pointer_move(-1, ox, oy);
                    }
                }
                break;
            case SDL_FINGERDOWN:
            case SDL_FINGERMOTION:
            case SDL_FINGERUP: {
#if SDL_VERSION_ATLEAST(2, 0, 10)
                // Only direct touch screens: a laptop trackpad reports indirect fingers with pad-normalised coordinates.
                if (SDL_GetTouchDeviceType(ev.tfinger.touchId) != SDL_TOUCH_DEVICE_DIRECT) break;
#endif
                const int64_t id = int64_t(ev.tfinger.fingerId);
                if (ev.type == SDL_FINGERUP) {
                    ps.up(id);
                    break;
                }
                int ow = 0, oh = 0;
                SDL_GetRendererOutputSize(ren, &ow, &oh);
                if (ow <= 0 || oh <= 0) break;
                const int ox = std::clamp(int(ev.tfinger.x * float(ow)), 0, ow - 1);
                const int oy = std::clamp(int(ev.tfinger.y * float(oh)), 0, oh - 1);
                if (ev.type == SDL_FINGERDOWN) pointer_down(id, ox, oy);
                else pointer_move(id, ox, oy);
                break;
            }
            default:
                break;
        }
    };

    // Lay the window out before the first tick so scripted pointer events at tick 0 hit the real controls.
    {
        int ow = 0, oh = 0;
        SDL_GetRendererOutputSize(ren, &ow, &oh);
        if (ow > 0 && oh > 0) relayout(ow, oh);
    }

    while (running && !g_quit_requested) {
        if (opt.explicit_ticks && total_ticks >= opt.ticks) break;

        request_menu_return = false;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) handle_event(ev);

        const uint64_t now = SDL_GetPerformanceCounter();
        double dt = double(now - prev_counter) / freq;
        prev_counter = now;
        if (dt > 0.1) dt = 0.1;
        accum += dt;

        int steps = 0;
        while (accum >= tick_sec && steps < 4 && running && !g_quit_requested) {
            if (opt.explicit_ticks && total_ticks >= opt.ticks) {
                running = false;
                break;
            }
            accum -= tick_sec;
            ++steps;

            auto sit = script.find(total_ticks);
            if (sit != script.end()) scripted_buttons = sit->second;

            // --pointer-script: synthetic left-mouse events through the same handler, before this tick's buttons.
            for (; next_pointer_event < pointer_events.size() && pointer_events[next_pointer_event].tick <= total_ticks;
                 ++next_pointer_event) {
                const PointerEvent& pe = pointer_events[next_pointer_event];
                SDL_Event se;
                std::memset(&se, 0, sizeof(se));
                if (pe.kind == 'm') {
                    se.type = SDL_MOUSEMOTION;
                    se.motion.state = SDL_BUTTON_LMASK;
                    se.motion.x = pe.x;
                    se.motion.y = pe.y;
                } else {
                    se.type = pe.kind == 'd' ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
                    se.button.button = SDL_BUTTON_LEFT;
                    se.button.state = pe.kind == 'd' ? SDL_PRESSED : SDL_RELEASED;
                    se.button.x = pe.x;
                    se.button.y = pe.y;
                }
                handle_event(se);
            }

            // Raw buttons (what the pressed art shows) vs the cart's buttons, which add MENU's chord outside the bootloader.
            const int raw_buttons = input.poll_buttons() | scripted_buttons | ps.game_bits() | ps.take_latched();
            const int buttons = raw_buttons | ((ps.menu_held() && !current.is_bootloader) ? kBtnMenuChord : 0);
            last_buttons = raw_buttons;
            const bool chord_held = ((buttons & kBtnMenuChord) == kBtnMenuChord) || input.poll_guide();
            if (wait_chord_release) {
                if (!chord_held && (buttons & kBtnMenuChord) == 0) {
                    wait_chord_release = false;
                }
                chord_ticks = 0;
            } else if (chord_held) {
                ++chord_ticks;
                if (chord_ticks == kChordHoldTicks) request_menu_return = true;
            } else {
                chord_ticks = 0;
            }

            if (request_menu_return) {
                request_menu_return = false;
                chord_ticks = 0;
                wait_chord_release = true;
                if (ec_saves_dirty()) save_cart_saves(opt.saves_dir, current);
                if (current.is_bootloader) {
                    running = false;
                    break;
                }
                CartSource boot;
                if (resolve_bootloader_cart(opt.scripts_dir, market.install_dir(), boot, opt.quiet) && boot.is_bootloader) {
                    synth.clear_voices();
                    if (load_cart_with_watchdog(boot, opt.saves_dir, opt.quiet, watchdog_armed, &market)) {
                        current = std::move(boot);
                    }
                } else {
                    running = false;
                }
                ++total_ticks;
                break;
            }

            // Mask the reserved Select+Start chord (and any held chord buttons right after a
            // bootloader return) so holding Select+Start never triggers START/launch in the menu.
            const int cart_buttons = (wait_chord_release || chord_held)
                ? (buttons & ~kBtnMenuChord)
                : buttons;

            const int trc = ec_tick(cart_buttons);
            flush_console_log(opt.quiet);
            if (!opt.no_audio) {
                synth.queue_events(ec_audio_ptr(), ec_audio_count(), ec_audio_music());
            }
            if (ec_saves_dirty()) {
                save_cart_saves(opt.saves_dir, current);
            }
            if (trc != 0) {
                if (watchdog_armed && current.is_bootloader && current.from_disk_override) {
                    quarantine_bootloader_override(current.override_dir, current.override_path, opt.quiet);
                    watchdog_armed = false;
                    CartSource fallback;
                    if (find_embedded_cart("launcher", fallback) || find_embedded_cart("bootloader", fallback)) {
                        synth.clear_voices();
                        if (load_cart_into_core(fallback, opt.saves_dir, opt.quiet, &market)) {
                            current = std::move(fallback);
                            ++total_ticks;
                            continue;
                        }
                    }
                }
                std::fprintf(stderr, "trap in cart '%s': %.*s\n",
                             current.id.c_str(), ec_diag_len(), ec_diag_ptr());
                if (opt.explicit_ticks) {
                    exit_code = 70;
                    running = false;
                    break;
                }
            } else if (watchdog_armed) {
                clear_bootloader_watchdog(current, watchdog_armed);
            }

            market.poll();
            if (market.take_bootloader_reload()) {
                CartSource next_boot;
                if (resolve_bootloader_cart(opt.scripts_dir, market.install_dir(), next_boot, opt.quiet)) {
                    synth.clear_voices();
                    if (load_cart_with_watchdog(next_boot, opt.saves_dir, opt.quiet, watchdog_armed, &market)) {
                        current = std::move(next_boot);
                    }
                }
            }

            if (ec_has_pending_launch()) {
                char name_buf[128] = {};
                const int idx = ec_take_pending_launch(name_buf, int(sizeof(name_buf)));
                if (idx >= 0) {
                    if (ec_saves_dirty()) save_cart_saves(opt.saves_dir, current);
                    CartSource next;
                    if (find_scripts_dir_file(opt.scripts_dir, name_buf, next) ||
                        (!market.install_dir().empty() && market.install_dir() != opt.scripts_dir &&
                         find_scripts_dir_file(market.install_dir(), name_buf, next)) ||
                        find_catalog_cart_by_index(idx, next) ||
                        resolve_cart_request(name_buf, opt.scripts_dir, market.install_dir(), next, opt.quiet)) {
                        ++launch_count;
                        if (!opt.quiet) {
                            std::printf("LAUNCH t=%d target=%s idx=%d\n", total_ticks, next.id.c_str(), idx);
                        }
                        synth.clear_voices();
                        if (load_cart_with_watchdog(next, opt.saves_dir, opt.quiet, watchdog_armed, &market)) {
                            current = std::move(next);
                        }
                    }
                }
            }
            ++total_ticks;
        }

        render_fb_rgba(rgba.data(), fb_w, fb_h);
        SDL_UpdateTexture(tex, nullptr, rgba.data(), fb_w * int(sizeof(uint32_t)));

        int out_w = init_w, out_h = init_h;
        SDL_GetRendererOutputSize(ren, &out_w, &out_h);
        if (out_w <= 0 || out_h <= 0) {  // minimised: skip the frame
            if (steps == 0) SDL_Delay(1);
            continue;
        }
        if (out_w != lay_w || out_h != lay_h) relayout(out_w, out_h);
        const bool menu_now = ps.menu_held();
        if (tex_border && lay.mode == sh::Mode::Full &&
            (border_state.pressed_bits != last_buttons || border_state.menu_down != menu_now || border_state.hints_on != hints_on)) {
            border_state.pressed_bits = last_buttons;
            border_state.menu_down = menu_now;
            border_state.hints_on = hints_on;
            sh::Canvas cv = sh::make_canvas(border_buf.data(), lay_w, lay_h);
            sh::draw_border_region(lay, sh::spec::kPaletteDark, border_state, cv, lay.controls);
            const sh::IRect& c = lay.controls;
            if (c.x0 < c.x1 && c.y0 < c.y1) {
                SDL_Rect r{c.x0, c.y0, c.x1 - c.x0, c.y1 - c.y0};
                SDL_UpdateTexture(tex_border, &r, border_buf.data() + size_t(c.y0) * size_t(lay_w) + size_t(c.x0),
                                  lay_w * int(sizeof(uint32_t)));
            }
        }
        render_frame(true);

        if (steps == 0) SDL_Delay(1);
    }

    if (ec_saves_dirty()) save_cart_saves(opt.saves_dir, current);
    if (!opt.dump_ppm.empty() && !write_lit_ppm_3x(opt.dump_ppm)) {
        std::fprintf(stderr, "error: failed to write PPM '%s'\n", opt.dump_ppm.c_str());
        exit_code = 1;
    }

    if (opt.explicit_ticks && !opt.quiet) {
        const uint8_t* fb = ec_framebuffer();
        const uint32_t fb_hash = fb ? fnv1a_32(fb, size_t(fb_w) * size_t(fb_h)) : 0u;
        std::printf("DONE cart=%s ticks=%d launches=%d catalog=%d fb_fnv=%08x\n",
                    current.id.c_str(), total_ticks, launch_count, ec_catalog_count(), fb_hash);
    }

    // --dump-window-ppm: re-render the last frame without presenting and read the pixels back.
    if (!opt.dump_window_ppm.empty()) {
        int out_w = init_w, out_h = init_h;
        SDL_GetRendererOutputSize(ren, &out_w, &out_h);
        if (out_w <= 0 || out_h <= 0) {
            std::fprintf(stderr, "error: window has no drawable area for --dump-window-ppm\n");
            exit_code = 1;
        } else {
            if (out_w != lay_w || out_h != lay_h) relayout(out_w, out_h);
            render_fb_rgba(rgba.data(), fb_w, fb_h);
            SDL_UpdateTexture(tex, nullptr, rgba.data(), fb_w * int(sizeof(uint32_t)));
            render_frame(false);
            std::vector<uint8_t> rgb(size_t(out_w) * size_t(out_h) * 3);
            if (SDL_RenderReadPixels(ren, nullptr, SDL_PIXELFORMAT_RGB24, rgb.data(), out_w * 3) != 0) {
                std::fprintf(stderr, "error: SDL_RenderReadPixels failed: %s\n", SDL_GetError());
                exit_code = 1;
            } else if (!write_window_ppm(opt.dump_window_ppm, out_w, out_h, rgb.data())) {
                std::fprintf(stderr, "error: failed to write PPM '%s'\n", opt.dump_window_ppm.c_str());
                exit_code = 1;
            } else if (!opt.quiet) {
                SDL_RendererInfo info{};
                SDL_GetRendererInfo(ren, &info);
                print_window_line(opt, lay, info.name ? info.name : "unknown", sh::fnv_rgb_bytes(rgb.data(), rgb.size()));
            }
        }
    }

    if (!opt.dump_screen_state.empty()) {
        const uint8_t* d = ec_display();
        if (!write_screen_state(opt.dump_screen_state, opt.look, 0, opt.calm, 1.0f, d ? int(d[1]) : 100)) {
            std::fprintf(stderr, "error: failed to write screen state '%s'\n", opt.dump_screen_state.c_str());
            exit_code = 1;
        }
    }

    input.close_pad();
    synth.shutdown();
    if (tex_border) SDL_DestroyTexture(tex_border);
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return exit_code;
}

}  // namespace ember::pocket
