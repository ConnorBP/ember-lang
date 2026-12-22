// hb_fs.hpp - the files Hearthbox writes: where the user's Documents folder is, and paths that keep their letters.
// Every path in and out is UTF-8. On Windows the system is asked for the Documents folder (the one Explorer shows, OneDrive's
// backup included) and the wide-character calls are used; HOME is never read there. Elsewhere it is $HOME/Documents.
#pragma once
#include <cstdio>
#include <string>
#include <vector>

namespace hb {
std::string documentsDir();                                  // "" when the system has none
void makeDir(const std::string& utf8);
FILE* openFile(const std::string& utf8, const char* mode);   // fopen that takes a UTF-8 path
bool fileExists(const std::string& utf8);
std::vector<std::string> listFiles(const std::string& dir, const std::string& ext);   // names with that ending (".txt"), sorted
bool openFolder(const std::string& utf8);                    // shows the folder in the system's file browser
}
