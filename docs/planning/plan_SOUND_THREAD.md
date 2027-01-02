# The sound thread of the handheld

Built on `perf/sound-thread` from 2027-01-01. What one hears is meant to be the same; what it costs is not.

## 1. Why, and what came of it

Ridge Run and Cinder Run, the two games that are played most, got filters for their music in December, and with them the sound thread of the handheld (four slow ARM cores, 1.3 GHz) took nearly a quarter of a core. Measured on the ANS13 in real play, processor time of the sound thread in milliseconds a second (a picture is a 60th of it):

| | before (`addd8f96`) | filters in blocks | and the generator, the voices, the mixer |
|---|---|---|---|
| Ridge Run | 231.0 (3.85 a picture) | 126.0 | 71.4 (1.19 a picture) |
| Cinder Run | 280.0 (4.67 a picture) | 151.5 | 83.5 (1.39 a picture) |
| the synth and its filters alone, Ridge Run `drive` | 194 | 79 | 27 |

Of the 71 milliseconds that are left about 30 belong to the way from our samples to the speaker (section 5). No block came late in any of the runs.

In the browser a filtered lane takes half of what it took (Node 22 on the build machine, quality 1, one lane: Howl 33 to 16 ms a second, Cascade 41 to 21, Squelch 46 to 23, Prism 56 to 36).

## 2. Where the time went

Counted under QEMU for Ridge Run's `drive`, instructions a sample: the filter 2,337 and, in natives it called, another 330; the voices 190; the master compressor 90 and about 200 in the C library's sine, exponential, logarithm and power. The core starts one instruction a cycle, a multiplication's result comes four cycles later and a division of doubles holds everything for 19 (`plan_ARM_SPEED.md`), so counts are close to times here. Three causes:

1. **The filters worked out for every sample what is the same for thousands**: seven smoothers, two exponentials for gains that stand still, a tangent and an exponential for the cutoff, and ten divisions for two equations.
2. **The generator of ARM64 code keeps every value on the stack** and lets each operation fetch its two operands from there. That suits games. In a loop of a hundred multiplications three instructions of four moved numbers about.
3. **The compressor asked the C library** for five functions at every loud sample, and the voices were rendered one frame at a time.

## 3. The filters (`examples/filters`)

Still Ember scripts, run by the engine itself; the web takes the same ones as WebAssembly.

- They work on runs of up to 64 frames (`fx_run` in `parts/shared_b.ember`): the knobs are looked at, the cutoff's gain is worked out for each frame, and then the channel goes through the filter in one loop that keeps its state in locals (`fx_core` of each filter). While a knob is still on its way a run is one frame long, so the smoothing is what it was. What comes out does not depend on how the host cuts the sound into blocks; the lab checks that.
- A smoother ends on its target (at a distance of 1e-7) instead of creeping up to it for ever.
- The cutoff moves with every note, so its gain is needed for every frame: `fx_gain` writes the exponential and the tangent out as polynomials (relative error 7e-9 and 1e-11).
- The equations are the same. The secant gains of the limiters are fractions, and carried along as fractions a sample of Howl needs one division where it had ten; Cascade and Squelch put the divisions of a solution over one common denominator (four and five where there were twenty and more).
- The half-band filter of quality 1 uses its symmetry (18 products for 36 taps) and a straight window instead of a ring.

The state a plugin host saves keeps its layout.

**The reverb and the glue** (`reverb_room.ember`, `bus_glue.ember`) work on runs of up to 32 frames since 2027-01-01, too: the send, the four lines and the mix each in a loop of its own, the knobs looked at once a run, coefficients only after a knob has moved. Instructions a sample at quality 0: the reverb 1,204 to 356, the glue 837 to 194. No tune of ours uses them. Compared with the scripts before: 90 renderings each (both qualities, one to three channels, three rates; knobs that stand still, move at block starts and inside blocks, bypass, a sidechain, broken input), the largest single difference 132 and 121 dB below the sound. One thing was found on the way: the knobs now end on their target, and when they did so from a distance of 1e-7 the length of a reverb line, which is rounded to whole samples, could come out one sample longer or shorter than before. The reverb's knobs end from 1e-9 now.

## 4. The engine

- **`src/thin_emit_arm64_num.cpp`, a second ARM64 generator for functions that only work with numbers** (option `audio.num`; only `ember_aot` switches it on, for our own six scripts). Every value, constant and array address lives in a register for as long as it is needed (graph colouring over the function), operations name their three registers, the instructions of a block are put in an order in which a result is not waited for, a loop has one jump a turn, and the checks of `audio_load_sample` that are the same for every sample leave the loop. Howl: 798 to 241 instructions a sample, from the same script. It computes the same bits: the same operations on the same operands, nothing fused or reordered, the same traps. It knows 64-bit whole numbers, both floats, bools, global arrays, script and native calls; a function with anything else goes to the ordinary generator. `tests/emit_arm64_num_test.cpp` compares the two on programs made by chance and on shapes chance seldom makes.
- **Voices, mixer and compressor** (`console/native/pocket_audio*.hpp`): runs of up to 64 frames, four samples at a time, with NEON and with plain C++ that gives the same bits (`pocket_audio_kern.hpp`). A voice's place in its wave table is a 32-bit number that starts exact in every run, its envelope comes in straight lines and decays. The runs are counted from the note's own first frame, not from where the caller's block begins: when a block ends inside a run, the rest waits in the voice, and a slurred note that takes over in the middle of one works the run's first frames out again. So the sound has the same bits for blocks of any size, which the music plugin promises (its bounce, "stop and play again", its comparison with the console). In a slide of the pitch a run is only as long as the bend inside it stays below the rounding the old code had anyway. (For a day the runs did begin with the caller's block. It was cheaper by 0.2 million instructions a second, which is nothing, and the plugin's test found it.) The compressor's detector and gain stay a chain from sample to sample; its sine is a polynomial, its exponential is ours, and the logarithm and the power are only asked for where the level is reduced by more than 2 dB.
- **32-bit stereo for the device** on the handhelds: our floats used to be turned into the card's numbers by ALSA, one sample at a time. That saved little (72.6 to 71.4 ms a second).

The sound is the same bit for bit on x64 and ARM64 (ten renderings compared).

**The game does not wait for it** (2027-01-02). One lock guarded the synth, and a block holds it while it works. A tick of the game that came meanwhile stood still, in Ridge Run on the handheld for half a millisecond on average. Now such a tick leaves its records, filter row and mix row in an inbox (eight ticks; a copy of a few hundred bytes), and the block takes them in at its very end, under the lock, which is where the waiting tick would have been let in. So the anchor, the places of the notes and every sample are what they were; the three pins did not change. Two threads at full speed (20,000 ticks, half of them or more meeting a block in work) lose nothing and double nothing, ThreadSanitizer is silent.

## 5. The way to the speaker

On the ANS13 our samples go through ALSA's `plug`, `softvol` (the control `Master`, which the system's volume keys turn as far as we can tell from the mixer's list; not tried) and `dmix`. With silence only, measured by a small program: 28 to 34 ms a second for every form through this way, 6 past it. About a quarter of the whole thread sits at one address in ALSA's library, which we read as the place where `dmix` reads the card's buffer back sample by sample. Going past it would most likely put the volume keys out of use, so it stays.

What can go is built (`console/native/alsa_out.hpp`, `alsa_out_test`) and **switched off** until somebody has tried the volume keys, a headset and the handheld's sleep with it (the steps are in `docs/LINUX_HANDHELD.md`): with `EMBER_POCKET_AUDIO_OUT=alsa` the synth writes to ALSA itself, to the same device SDL would open. Measured on the ANS13 in ms a second, SDL's way against ours:

| | sound thread | thread that looks for sound cards | together |
|---|---|---|---|
| Ridge Run, in play | 69.9 to 66.5 | 4.9 to none | 74.8 to 66.5 |
| Ember Pong, its silent pause | 33.1 to asleep | 5.0 to none | 38.1 to nothing that shows |
| a cart with a beep every few seconds | 34.1 to 7.1 | 4.5 to none | 38.6 to 7.1 |

- **Asleep:** after half a second in which nothing sounds, no note waits and no effect rings on, or of a pause, the thread stops the card and sleeps. A note wakes it. Before the first new sample the card's buffer is filled with silence once, so that note is heard as late after its tick as any other: 82.3 to 82.4 ms in eight presses. Through SDL it was 45 to 56 ms to the callback, and what lies in the card's buffer on top (23 to 37 ms, measured apart).
- **Race:** a note can be queued in the moment the thread decides to sleep. The thread says that it sleeps before it looks the last time, and the waker looks after it has queued; the test runs that race, and with the order turned round it goes red.
- **The way back:** no libasound or a device that refuses: SDL's way, as before. Once it is the default, a sound server or SDL told to take another driver keep SDL's way, too.
- **SDL's own way cannot sleep.** A paused SDL device goes on getting silence from SDL's thread: 204,800 bytes a second paused, 196,608 playing (SDL 2.26, its `disk` driver). Only our callback stops, and in silence that does next to nothing anyway. Closing the device would stop the thread, but opening it again takes 6 to 21 ms on the ANS13, in the game's own thread and in front of the first note.

## 6. Is it the same sound?

`console_run CART --audio FILE --audio-mix` writes down what a cart asks for; `pocket_sound_cost FILE --out X` plays that through the synth with the handheld's settings; `sound_compare A B` says how far two such files are apart. 130 of the games' tunes and cues (the eight lands of Cairnlight by day and by night among them), 20 tunes made to use every filter, the reverb, the glue and the ducking, and two minutes of Ridge Run and of Cinder Run as they are played, all against `addd8f96`:

- The filters alone: the largest single difference in any of the 152 is 117 dB below the music.
- Everything, before the master compressor: 87 dB below.
- Everything, behind it: 60 dB below or less in all 152, and in most of them far less.
- The same with mutes, a pause, a game change and two changes of the loudness in between: no new difference, no click. (One tune reads -59 dB there: it is the difference it has anyway, measured against a tune the script has made quieter.)

The master compressor is the one part that can make more of a last digit. It decides every 32 samples whether it takes the level back or lets it rise, and where that is a close call the last digit of a float decides. In an earlier state of this work that happened in Iron Crater's `battle`, at one place of its loop, so every 9.6 seconds: the level was off by 0.01 dB and the difference faded, above -60 dB for 24 milliseconds, the largest single one at -47.6 dB. It was accepted on those facts. In the state as built it does not happen, by luck and not by design: any change of the arithmetic in front of the compressor can bring such a place about, another C library too.

**The pins** in `console/tests/audio_dump_golden.txt` are hashes of 16-bit samples and change with the last digit, so all three rows are new. The column for glibc 2.43 is empty until somebody reads the values from a run there; without it the test on that system asks only for the same sound twice.

## 7. Tools

| | |
|---|---|
| `pocket_sound_cost DUMP` | the cost of each part (voices, lanes, reverb, glue, master) of a real tune, in ms a second; with `--out` its samples; `--script` for mutes, pauses, game changes |
| `sound_compare A B`, `--selftest` | the same to an ear? with its controls |
| `console_run --audio FILE --audio-mix` | the records, the filter table and the mix table of every tick |
| `EMBER_AOT_JIT=2` at build time | the filters by the ordinary generator, to compare with |
| `EMBER_POCKET_AUDIO_FORMAT=float` or `s32` | what the device is given |
| `EMBER_POCKET_AUDIO_OUT=alsa` or `sdl` | who writes to the device |

## 8. Lessons

- **Count before you think.** The guess was that the filter's equations are dear. They were a third of it; the rest was work nobody needed and numbers carried to and fro.
- **The language was the brake in the end, not the script.** After the script was as lean as it gets, three instructions of four were still the generator's.
- **A hot address is not a cause.** One address in ALSA's library took much of the thread, and the change of format was blamed. The other format changed next to nothing, so it has to be something behind it.
- **Before an exact test is loosened, ask who relies on it.** The synth's test said that blocks of any size sound the same to the bit. It was in the way of the runs and was softened to "90 dB below"; the music plugin had built a promise on it.
- **An exact comparison is worth keeping as long as it can be had.** The filters were compared without the voices, the voices without the compressor, and so the one tune that stood out for a while could be explained.
