// hb_screen_parts.cpp - the PARTS page of Hearthbox's window: a strip for each part (mute, solo, level, pan, filter) and, below,
// the chosen part's sound and its filter.
#include "hb_screen_impl.hpp"

#include <algorithm>
#include <cmath>

namespace hb {

using namespace shell;
using ui::Rect;

namespace {
const std::uint8_t kPartCol[5] = {kGold, kOrange, kSky, kSilver, kRed};
}

void HbScreen::drawParts(Canvas& c) {
    const int sel = std::min(std::max(port_.view().part, 0), kPartsN - 1);
    const bool studio = plain(kSound) >= 0.5;
    for (int p = 0; p < kPartsN; ++p) {
        const int y = 30 + p * 17;
        const Rect row {6, y, 308, 16};
        ui::panel(c, row, p == sel ? kDeep : kNight, p == sel ? kAmber : kDeep);
        const bool lamp = now_ - lampAt_[p] < 0.15;
        c.rect(10, y + 6, 4, 4, lamp ? kCream : kSlate);
        c.text7(18, y + 5, partName(p), kPartCol[p]);
        add({6, y, 60, 16}, tSelectPart, std::string("CHOOSE ") + partName(p) + " TO SHAPE ITS SOUND", p);
        pToggle(c, {68, y + 2, 14, 12}, partId(p, pMute), "M", "MUTE THIS PART");
        pToggle(c, {84, y + 2, 14, 12}, partId(p, pSolo), "S", "ONLY THIS PART (AND OTHER SOLOS)");
        pSlider(c, {102, y + 3, 88, 10}, partId(p, pLevel), "", "LEVEL OF THE PART. DOUBLE CLICK RESETS");
        {
            const std::size_t pi = paramIndex(partId(p, pPan));
            const double pan = params()[pi].toPlain(port_.get(pi));
            const std::string t = std::fabs(pan) < 1 ? "C" : (pan < 0 ? "L" : "R") + std::to_string(int(std::lround(std::fabs(pan))));
            pSlider(c, {194, y + 3, 46, 10}, partId(p, pPan), "", "WHERE THE PART SITS, LEFT TO RIGHT", t);
        }
        pCycle(c, {244, y + 2, 66, 12}, partId(p, pFilter), "", "FILTER OF THIS PART. CLICK FOR THE NEXT");
    }
    // the chosen part
    const int by = 118;
    ui::panel(c, {6, by, 308, 136}, kInk, kDeep);
    c.text7(12, by + 4, std::string(partName(sel)) + " SOUND", kPartCol[sel]);
    if (!studio) {
        pButton(c, {104, by + 2, 150, 12}, "CONSOLE SOUND: USE STUDIO", tParamSeg, "THESE NEED STUDIO SOUND. CLICK TO SWITCH", false, 1, 0);
        hits_.back().idx = paramIndex(kSound);
    }
    if (sel != kChords) pToggle(c, {262, by + 2, 46, 12}, partId(sel, pVary), plain(partId(sel, pVary)) >= 0.5 ? "VARY ON" : "VARY", "VARY: THIS PART CHANGES A LITTLE EVERY PASS");
    int y = by + 17;
    if (sel == kDrums) {
        pCycle(c, {12, y, 96, 12}, kKit, "KIT", "THE DRUM SOUNDS");
        pSlider(c, {112, y, 96, 12}, kKitTune, "TUNE", "TUNE OF THE DRUMS");
        pSlider(c, {212, y, 96, 12}, kKick, "KICK", "KICK LEVEL");
        y += 14;
        pSlider(c, {12, y, 96, 12}, kSnare, "SNARE", "SNARE LEVEL");
        pSlider(c, {112, y, 96, 12}, kHat, "HAT", "HAT LEVEL");
    } else {
        pCycle(c, {12, y, 96, 12}, partId(sel, pWave), "WAVE", "THE WAVE. TUNE: THE TUNE'S OWN");
        pSlider(c, {112, y, 96, 12}, partId(sel, pOctave), "OCTAVE", "MOVE THE PART UP OR DOWN BY OCTAVES");
        pSlider(c, {212, y, 96, 12}, partId(sel, pVoices), "VOICES", "STACKED VOICES, 1 TO 3");
        y += 14;
        pSlider(c, {12, y, 96, 12}, partId(sel, pDetune), "DETUNE", "SPREAD OF THE STACKED VOICES");
        pSlider(c, {112, y, 96, 12}, partId(sel, pSub), "SUB", "A SOFT NOTE AN OCTAVE BELOW");
        pSlider(c, {212, y, 96, 12}, partId(sel, pLength), "LENGTH", "HOW LONG EACH NOTE LASTS");
    }
    y += 16;
    c.text7(12, y + 3, "FILTER", kAmber);
    pSegments(c, 52, y, 260, 12, partId(sel, pFilter), {kFilterMyScript}, "THE FILTER OF THIS PART", {"NONE", "HOWL", "CASCADE", "PRISM", "SQUELCH"});
    const int fpos = int(std::lround(plain(partId(sel, pFilter))));
    const bool live = fpos != kFilterNone;
    y += 16;
    const int cy = y + 16;
    static const std::uint32_t ko[6] = {pCutoff, pReso, pDrive, pEnv, pEnvDecay, pFLevel};
    static const char* const kn[6] = {"CUTOFF", "RESO", "DRIVE", "ENV", "DECAY", "LEVEL"};
    static const char* const kh[6] = {"WHERE THE FILTER OPENS", "RING AT THE CUTOFF", "PUSH THE SOUND INTO THE FILTER", "HOW MUCH EACH NOTE OPENS THE FILTER",
                                     "HOW LONG THE OPENING LASTS", "LEVEL AFTER THE FILTER"};
    for (int k = 0; k < 6; ++k) pKnob(c, 30 + k * 52, cy, 12, partId(sel, ko[k]), kn[k], kh[k], live);
    y = cy + 34;
    pCycle(c, {12, y, 100, 12}, partId(sel, pFMode), "MODE", "THE FILTER'S MODE");
    pSlider(c, {116, y, 192, 12}, partId(sel, pShape), "SHAPE", "SHAPE OF THE FILTER");
}

} // namespace hb
