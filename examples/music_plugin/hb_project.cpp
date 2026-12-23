#include "hb_project.hpp"

namespace hb {

Project::Project() {
    recipe_.mood = 0; recipe_.key = 5; recipe_.mode = 6; recipe_.bars = 4; recipe_.tps = 10; recipe_.seed = 1; recipe_.slides = 1;
    std::snprintf(recipe_.name, sizeof recipe_.name, "first_light");
    std::lock_guard<std::mutex> g(m_);
    Rows w;
    if (maker_.makeTune(recipe_, Rows{}, w)) { rows_ = w; Rows s = rows_; applySlides(recipe_, s); publish(printTune(recipe_, s, tail_)); }
}

bool Project::publish(const std::string& text) {
    TuneBox& b = slot_[back_];
    std::string err;
    if (!parseTune(text.data(), int(text.size()), b, err)) return false;
    text_ = text;
    box_ = b;
    back_ = shared_.exchange(back_ | 4, std::memory_order_acq_rel) & 3;
    changes_.fetch_add(1, std::memory_order_relaxed);
    return true;
}

const TuneBox* Project::poll() noexcept {
    if (!(shared_.load(std::memory_order_acquire) & 4)) return nullptr;
    front_ = shared_.exchange(front_, std::memory_order_acq_rel) & 3;
    return &slot_[front_];
}

bool Project::undo() {
    std::lock_guard<std::mutex> g(m_);
    if (undo_.empty()) return false;
    Snap s = undo_.back();
    if (!publish(s.text)) return false;
    undo_.pop_back();
    recipe_ = s.recipe; rows_ = s.rows; tail_ = s.tail;
    return true;
}
bool Project::canUndo() const { std::lock_guard<std::mutex> g(m_); return !undo_.empty(); }

bool Project::replace(const std::string& text, const Recipe& recipe) {
    std::lock_guard<std::mutex> g(m_);
    const Snap before{text_, recipe_, rows_, tail_};
    Rows w;
    if (!publish(text)) return false;
    if (!before.text.empty()) { undo_.push_back(before); if (undo_.size() > 50) undo_.erase(undo_.begin()); }
    recipe_ = recipe;
    if (rowsFromText(text, w)) { rows_ = w; tail_ = tailOfText(text); }
    return true;
}

bool Project::generate(int part) {
    std::lock_guard<std::mutex> g(m_);
    Rows w;
    Recipe r = recipe_;
    if (part < 0) {
        if (r.edited) { /* a hand edit's rows are the prior of the locked parts */ }
        if (!maker_.makeTune(r, rows_, w)) return false;
    } else {
        if (!maker_.reroll(r, part, rows_, w)) return false;
    }
    r.edited = false;
    Rows s = w;
    applySlides(r, s);
    {   // what is kept stays as written: a kept lead with its slides, and, when one part is made again, every other part (but a new chord
        // row, which the lead is fitted to)
        Rows old;
        const bool have = rowsFromText(text_, old);
        auto keep = [&](std::string& dst, const std::string& src) { if (have && dst.size() == src.size()) dst = src; };
        if ((r.locks >> kLead) & 1) keep(s.lead, old.lead);
        if (part >= 0 && part != kChords) {
            if (part != kLead) keep(s.lead, old.lead);
            if (part != kBass) keep(s.bass, old.bass);
            if (part != kArp) keep(s.arp, old.arp);
            if (part != kDrums) keep(s.drums, old.drums);
            keep(s.chords, old.chords);
        }
    }
    const Snap before{text_, recipe_, rows_, tail_};
    if (!publish(printTune(r, s, tail_))) return false;
    if (!before.text.empty()) { undo_.push_back(before); if (undo_.size() > 50) undo_.erase(undo_.begin()); }
    recipe_ = r; rows_ = w;
    return true;
}

void Project::newSeed() {
    std::lock_guard<std::mutex> g(m_);
    recipe_.seed = int((std::uint64_t(recipe_.seed) * 1103515245ull + 12345ull) % 1000000ull);
}

bool Project::setText(const std::string& text, std::string& err) {
    std::lock_guard<std::mutex> g(m_);
    TuneBox probe;
    if (text.size() > 4096 || !parseTune(text.data(), int(text.size()), probe, err)) { if (err.empty()) err = "too long"; return false; }
    Rows w;
    const Snap before{text_, recipe_, rows_, tail_};
    if (!publish(text)) return false;
    if (!before.text.empty() && before.text != text) { undo_.push_back(before); if (undo_.size() > 50) undo_.erase(undo_.begin()); }
    if (rowsFromText(text, w)) { rows_ = w; tail_ = tailOfText(text); }
    TuneInfo ti;
    if (tuneInfo(probe, ti)) { recipe_.tps = ti.tps; recipe_.key = ti.key; recipe_.mode = ti.mode; }
    recipe_.slides = 0;
    recipe_.edited = true;
    return true;
}

bool Project::restore(const std::string* text, const Recipe* recipe) {
    std::lock_guard<std::mutex> g(m_);
    if (recipe) recipe_ = *recipe;
    if (!text) return true;
    Rows w;
    if (!publish(*text)) return false;
    if (rowsFromText(*text, w)) { rows_ = w; tail_ = tailOfText(*text); }
    return true;
}

void Project::setRecipe(const Recipe& r) { std::lock_guard<std::mutex> g(m_); recipe_ = r; }
Recipe Project::recipe() const { std::lock_guard<std::mutex> g(m_); return recipe_; }
std::string Project::text() const { std::lock_guard<std::mutex> g(m_); return text_; }
TuneInfo Project::info() const { std::lock_guard<std::mutex> g(m_); TuneInfo t; tuneInfo(box_, t); return t; }
bool Project::copyBox(TuneBox& out) const { std::lock_guard<std::mutex> g(m_); out = box_; return out.valid; }
void Project::setLock(int part, bool on) { std::lock_guard<std::mutex> g(m_); if (part >= 0 && part < kParts) { if (on) recipe_.locks |= 1u << part; else recipe_.locks &= ~(1u << part); } }

} // namespace hb
