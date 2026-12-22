// hb_project.hpp - the project's tune as the plugin keeps it: the recipe, the rows, the text, and the hand-over of the finished
// tune to the audio thread. Control thread writes (under a lock); the audio thread only polls and never waits.
#pragma once

#include "make.hpp"
#include "seq.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace hb {

class Project {
public:
    Project();

    // ---- control thread
    bool generate(int part);                       // -1: a new tune from the recipe (locks stay); 0..4: that part again
    void newSeed();                                // the next seed (a plain counter walk, so a project is reproducible)
    bool setText(const std::string& text, std::string& err);   // a hand edit or a loaded text; false (and nothing changes) when it does not parse
    bool restore(const std::string* text, const Recipe* recipe);  // a state load: the text is the tune; the recipe says how it was made
    void setRecipe(const Recipe& r);
    Recipe recipe() const;
    std::string text() const;
    TuneInfo info() const;
    bool copyBox(TuneBox& out) const;
    std::uint32_t changes() const { return changes_.load(std::memory_order_relaxed); }
    void setLock(int part, bool on);
    bool undo();                                   // back to the tune and recipe before the last change (the last 50 are kept)
    bool canUndo() const;
    // the whole of one tune as saved and loaded: text and recipe (a preset, a .tune file)
    bool replace(const std::string& text, const Recipe& recipe);

    // ---- audio thread: the newest finished tune, once; null when there is nothing new
    const TuneBox* poll() noexcept;

private:
    struct Snap { std::string text; Recipe recipe; Rows rows; std::string tail; };
    std::vector<Snap> undo_;
    bool publish(const std::string& text);         // parses and hands over; caller holds the lock
    mutable std::mutex m_;
    Maker maker_;
    Recipe recipe_;
    Rows rows_;                                    // the rows as generated: no slides in them
    std::string tail_;
    std::string text_;
    TuneBox box_;
    TuneBox slot_[3];
    int back_ {0};
    int front_ {2};
    std::atomic<int> shared_ {1};
    std::atomic<std::uint32_t> changes_ {0};
};

} // namespace hb
