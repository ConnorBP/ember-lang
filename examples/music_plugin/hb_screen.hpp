// hb_screen.hpp - what Hearthbox's window needs from the plugin. The window itself is a plain test screen for now; the console-style
// menu replaces it without touching the plugin (it uses only this port).
#pragma once

#include "shell_view.hpp"
#include "make.hpp"

#include <cstddef>
#include <memory>
#include <string>

namespace hb {

class Port {
public:
    virtual ~Port() = default;
    virtual double get(std::size_t index) = 0;
    virtual void begin(std::size_t index) = 0;
    virtual void set(std::size_t index, double norm) = 0;
    virtual void end(std::size_t index) = 0;
    virtual Recipe recipe() = 0;
    virtual void setRecipe(const Recipe& r) = 0;
    virtual void generate(int part) = 0;            // -1 a new tune, else one part again
    virtual void newSeed() = 0;
    virtual std::string saveMidi() = 0;             // where the file went, or the reason it did not
    virtual void setListen(bool on) = 0;
    virtual bool listening() = 0;
    virtual std::int64_t step() = 0;
    virtual double meter() { return 0.0; }
    virtual double reductionDb() { return 0.0; }
    virtual bool safetyTripped() { return false; }
    virtual void safetyReset() {}
    virtual std::string tuneName() = 0;

    // ---- the tune as text (the window's TUNE and PATTERN pages)
    virtual std::string tuneText() = 0;
    virtual bool setTuneText(const std::string& text, std::string& error) = 0;   // false: the console's parser said no (the message is in `error`) and nothing changed
    virtual bool undo() = 0;
    virtual bool canUndo() = 0;
    virtual std::uint32_t changes() = 0;            // moves whenever the tune or the recipe changes: lets a page cache what it reads
    // ---- where the music is: the section (0 main, 1..4) and the step in it, or -1 when it is not playing now
    virtual int playSection() { return 0; }
    virtual int playStep() { return -1; }
    virtual std::uint32_t partNotes(int part) { (void)part; return 0; }   // notes the part has started so far: the strips flash when it grows
    // ---- files
    virtual std::string userFolder() = 0;           // where saved things go; "" when there is none
    virtual void openFolder() {}                    // shows that folder in the system's file browser
    virtual std::string saveTuneFile() = 0;         // the tune as <name>.tune there: the path, or "" when it failed
    virtual std::string loadTuneFile() = 0;         // reads <name>.tune again (edited elsewhere): "" when it worked, else the reason
    // ---- what the window remembers with the project
    struct View { int page {0}; int part {0}; };
    virtual View& view() { static View v; return v; }
    virtual std::string presetName() { return {}; }
    virtual void setPresetName(const std::string&) {}
    virtual void replaceTune(const std::string& text, const Recipe& r) = 0;   // a user preset: its text and recipe at once
};

std::unique_ptr<shell::Screen> makeScreen(Port& port);

} // namespace hb
