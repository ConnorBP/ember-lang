// ps_fs.hpp - the files both plugins write: where the user's Documents folder is, paths that keep their letters, and the button
// that shows a folder. Shared by Cinderbox (fp_fs.hpp) and Hearthbox (hb_fs.hpp), which forward to it.
// Every path in and out is UTF-8. On Windows a std::string path is read by the system in the ANSI code page, so the wide-character
// calls are used and the Documents folder comes from the system (the one Explorer shows, OneDrive's backup included); HOME is never
// read there. Elsewhere it is $HOME/Documents.
#pragma once
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace ps {

inline std::filesystem::path pathOf(const std::string& utf8) {
#if defined(_WIN32)
    return std::filesystem::u8path(utf8);
#else
    return std::filesystem::path(utf8);
#endif
}
inline std::string utf8Of(const std::filesystem::path& p) { return p.u8string(); }

std::string documentsDir();                                  // "" when the system has none
void makeDir(const std::string& utf8);
FILE* openFile(const std::string& utf8, const char* mode);   // fopen that takes a UTF-8 path
bool fileExists(const std::string& utf8);
std::vector<std::string> listFiles(const std::string& dir, const std::string& ext);   // names with that ending (".txt"), sorted
bool openFolder(const std::string& utf8);                    // made first if it is not there; shown in the system's file browser

} // namespace ps
