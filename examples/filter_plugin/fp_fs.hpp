// fp_fs.hpp - where the player's files live, and paths that keep their letters.
// Every path the plugin handles is UTF-8. On Windows a std::string path is read by the system in the ANSI code page, so a user
// folder with an accent in it (C:\Users\Zoe\Documents with an e acute) would not open; pathOf() turns the UTF-8 text into a path the
// wide-character calls take. Elsewhere it is the same text.
#pragma once

#include <filesystem>
#include <string>

namespace fp {

inline std::filesystem::path pathOf(const std::string& utf8) {
#if defined(_WIN32)
    return std::filesystem::u8path(utf8);
#else
    return std::filesystem::path(utf8);
#endif
}
inline std::string utf8Of(const std::filesystem::path& p) {
    return p.u8string();
}

std::string documentsDir();                       // the Documents folder the system shows ("" when there is none); Windows asks the system, HOME is never read
bool openFolder(const std::string& utf8);         // shows the folder in the system's file browser (made first if it is not there yet)

} // namespace fp
