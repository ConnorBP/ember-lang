// hb_fs.hpp - the files Hearthbox writes. The work is in examples/plugin_shell/ps_fs.*, shared with Cinderbox; this header keeps
// the names Hearthbox's code uses. Every path in and out is UTF-8; on Windows the system is asked for the Documents folder.
#pragma once
#include "ps_fs.hpp"

namespace hb {
using ps::documentsDir;
using ps::makeDir;
using ps::openFile;
using ps::fileExists;
using ps::listFiles;
using ps::openFolder;
}
