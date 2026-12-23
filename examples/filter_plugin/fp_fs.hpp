// fp_fs.hpp - where the player's files live, and paths that keep their letters. The work is in examples/plugin_shell/ps_fs.*, which
// Hearthbox uses as well; this header only keeps the names Cinderbox's code uses. Every path is UTF-8; see ps_fs.hpp.
#pragma once

#include "ps_fs.hpp"

namespace fp {
using ps::pathOf;
using ps::utf8Of;
using ps::documentsDir;   // the Documents folder the system shows ("" when there is none); Windows asks the system, HOME is never read
using ps::openFolder;     // shows the folder in the system's file browser (made first if it is not there yet)
}
