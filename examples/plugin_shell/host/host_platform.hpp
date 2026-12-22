// host_platform.hpp - the part of the test host that differs by system: a parent window for the plugin's view, the
// pump that runs its events and timers, OS-level mouse input to the plugin's own child window, and a capture of the
// window's real pixels where the system allows it.
#pragma once

#include "vst3_view_abi.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace hostp {

bool init(bool mapWindows);                          // false: no display / no GUI session (the view tests are then not run)
void shutdown();
void* createParent(int w, int h);                    // HWND, NSView* or the X11 window id
void destroyParent(void* parent);
void resizeParent(void* parent, int w, int h);
void pump(int milliseconds);                         // run the window system's events and the plugin's timers
Steinberg::FUnknown* runLoop();                      // Linux: the object IPlugFrame answers IRunLoop with; else nullptr
int childCount(void* parent);                        // views inside the parent
void mouseMove(void* parent, int x, int y);
void mouseButton(void* parent, int x, int y, int button, bool down, int clickCount);   // button 1 = left, 3 = right
bool mouseWheel(void* parent, int x, int y, int notches);   // false: not possible on this system
bool capture(void* parent, std::vector<std::uint32_t>& rgb, int& w, int& h);           // real window pixels
unsigned guiObjects();                               // GDI + USER objects of this process (Windows), else 0
std::size_t heapBytes();                             // bytes in use on the heap (best effort), 0 if unknown
std::size_t heapSlack(int cycles);                   // how much growth over `cycles` counts as noise
int droppedEvents();                                // X11: injected events that found their window already closed
int xErrorCount();                                  // X11: protocol errors seen so far (other systems: 0)
bool memoryIsAuthoritative();                        // false where the system frees window objects late (the object counts are the check)
std::string describe();                              // "X11 :0 (parent unmapped)", "Win32", ...

} // namespace hostp
