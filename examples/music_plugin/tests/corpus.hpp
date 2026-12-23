// corpus.hpp - the tune texts the tests run on: the console's pinned tunes and every music(r"""...""") block of the carts.
#pragma once
#include <dirent.h>
#include <algorithm>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace hbtest {

struct NamedTune { std::string name, text; };

// text files read as one text: a checkout that turned the line ends into CR LF (Windows) must not change what is compared
inline std::string readFile(const std::string& p) { std::ifstream f(p, std::ios::binary); std::stringstream s; s << f.rdbuf(); std::string t = s.str(); t.erase(std::remove(t.begin(), t.end(), '\r'), t.end()); return t; }

inline std::vector<std::string> listDir(const std::string& d, const std::string& ext) {
    std::vector<std::string> r;
    if (DIR* dir = opendir(d.c_str())) {
        while (dirent* e = readdir(dir)) {
            const std::string n = e->d_name;
            if (n.size() > ext.size() && n.compare(n.size() - ext.size(), ext.size(), ext) == 0) r.push_back(n);
        }
        closedir(dir);
    }
    std::sort(r.begin(), r.end());
    return r;
}

// `root` is the repository root
inline std::vector<NamedTune> pinnedTunes(const std::string& root) {
    std::vector<NamedTune> r;
    for (const auto& n : listDir(root + "/console/tests/music", ".tune")) r.push_back({n.substr(0, n.size() - 5), readFile(root + "/console/tests/music/" + n)});
    return r;
}

inline std::vector<NamedTune> cartTunes(const std::string& root) {
    std::vector<NamedTune> r;
    for (const auto& n : listDir(root + "/console/carts", ".ember")) {
        const std::string src = readFile(root + "/console/carts/" + n);
        std::size_t p = 0; int k = 0;
        while ((p = src.find("music(r\"\"\"", p)) != std::string::npos) {
            p += 10;
            const std::size_t e = src.find("\"\"\"", p);
            if (e == std::string::npos) break;
            r.push_back({n.substr(0, n.size() - 6) + "#" + std::to_string(k++), src.substr(p, e - p)});
            p = e + 3;
        }
    }
    return r;
}

}  // namespace hbtest
