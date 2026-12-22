#include "hb_fs.hpp"
#include <algorithm>
#include <cstdlib>
#if defined(_WIN32)
#include <windows.h>
#include <shlobj.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace hb {
#if defined(_WIN32)
namespace {
std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(std::size_t(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &w[0], n);
    for (auto& c : w) if (c == L'/') c = L'\\';
    return w;
}
std::string narrow(const wchar_t* w, int n) {
    if (n <= 0) return {};
    const int m = WideCharToMultiByte(CP_UTF8, 0, w, n, nullptr, 0, nullptr, nullptr);
    std::string s(std::size_t(m > 0 ? m : 0), '\0');
    if (m > 0) WideCharToMultiByte(CP_UTF8, 0, w, n, &s[0], m, nullptr, nullptr);
    return s;
}
}
std::string documentsDir() {
    wchar_t buf[MAX_PATH + 1] = {0};
    if (SHGetFolderPathW(nullptr, CSIDL_PERSONAL | CSIDL_FLAG_CREATE, nullptr, SHGFP_TYPE_CURRENT, buf) != S_OK) return {};
    std::string s = narrow(buf, int(wcslen(buf)));
    for (auto& c : s) if (c == '\\') c = '/';
    return s;
}
void makeDir(const std::string& d) { CreateDirectoryW(wide(d).c_str(), nullptr); }
FILE* openFile(const std::string& p, const char* mode) {
    wchar_t m[8] = {0};
    for (int i = 0; i < 7 && mode[i]; ++i) m[i] = wchar_t(mode[i]);
    return _wfopen(wide(p).c_str(), m);
}
std::vector<std::string> listFiles(const std::string& dir, const std::string& ext) {
    std::vector<std::string> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wide(dir + "/*" + ext).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) out.push_back(narrow(fd.cFileName, int(wcslen(fd.cFileName)))); } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end());
    return out;
}
bool openFolder(const std::string& d) {
    const std::wstring arg = L"\"" + wide(d) + L"\"";
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL)) > 32;
}
#else
std::string documentsDir() {
    const char* home = std::getenv("HOME");
    return std::string(home && *home ? home : ".") + "/Documents";
}
void makeDir(const std::string& d) { mkdir(d.c_str(), 0755); }
FILE* openFile(const std::string& p, const char* mode) { return std::fopen(p.c_str(), mode); }
std::vector<std::string> listFiles(const std::string& dir, const std::string& ext) {
    std::vector<std::string> out;
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d)) { const std::string n = e->d_name; if (n.size() > ext.size() && n.compare(n.size() - ext.size(), ext.size(), ext) == 0) out.push_back(n); }
        closedir(d);
    }
    std::sort(out.begin(), out.end());
    return out;
}
bool openFolder(const std::string& d) {
    // only ever a folder path handed to the system's own opener, quoted for the shell
    std::string q = "'";
    for (char c : d) { if (c == '\'') q += "'\\''"; else q += c; }
    q += "'";
#if defined(__APPLE__)
    const std::string cmd = "open " + q + " >/dev/null 2>&1 &";
#else
    const std::string cmd = "xdg-open " + q + " >/dev/null 2>&1 &";
#endif
    return std::system(cmd.c_str()) == 0;
}
#endif
bool fileExists(const std::string& p) { FILE* f = openFile(p, "rb"); if (f) std::fclose(f); return f != nullptr; }
}
