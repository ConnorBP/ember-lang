#include "ps_fs.hpp"

#include <algorithm>
#include <cstdlib>
#include <system_error>
#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <shellapi.h>
#  include <shlobj.h>
#else
#  include <dirent.h>
#  include <sys/stat.h>
#endif

namespace ps {

#if defined(_WIN32)
namespace {
std::wstring wideOf(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(std::size_t(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &w[0], n);
    for (auto& c : w) if (c == L'/') c = L'\\';
    return w;
}
std::string narrowOf(const wchar_t* w, int n) {
    if (n <= 0) return {};
    const int m = WideCharToMultiByte(CP_UTF8, 0, w, n, nullptr, 0, nullptr, nullptr);
    std::string s(std::size_t(m > 0 ? m : 0), '\0');
    if (m > 0) WideCharToMultiByte(CP_UTF8, 0, w, n, &s[0], m, nullptr, nullptr);
    return s;
}
}
std::string documentsDir() {
    wchar_t buf[MAX_PATH + 1] = {0};
    // the folder Explorer shows as Documents, wherever it was moved (OneDrive's backup included)
    if (SHGetFolderPathW(nullptr, CSIDL_PERSONAL | CSIDL_FLAG_CREATE, nullptr, SHGFP_TYPE_CURRENT, buf) != S_OK) return {};
    return narrowOf(buf, int(wcslen(buf)));
}
void makeDir(const std::string& d) { CreateDirectoryW(wideOf(d).c_str(), nullptr); }
FILE* openFile(const std::string& p, const char* mode) {
    wchar_t m[8] = {0};
    for (int i = 0; i < 7 && mode[i]; ++i) m[i] = wchar_t(mode[i]);
    return _wfopen(wideOf(p).c_str(), m);
}
std::vector<std::string> listFiles(const std::string& dir, const std::string& ext) {
    std::vector<std::string> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wideOf(dir + "/*" + ext).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) out.push_back(narrowOf(fd.cFileName, int(wcslen(fd.cFileName)))); } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end());
    return out;
}
bool openFolder(const std::string& d) {
    std::error_code ec;
    std::filesystem::create_directories(pathOf(d), ec);
    // Explorer by its full path from the Windows folder, never found by a search that could include the host's own folder
    wchar_t winDir[MAX_PATH] = {0};
    const UINT wl = GetWindowsDirectoryW(winDir, MAX_PATH);
    if (wl == 0 || wl >= MAX_PATH) return false;
    const std::wstring explorer = std::wstring(winDir) + L"\\explorer.exe";
    const std::wstring arg = L"\"" + wideOf(d) + L"\"";
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", explorer.c_str(), arg.c_str(), nullptr, SW_SHOWNORMAL)) > 32;
}
#else
std::string documentsDir() {
    const char* home = std::getenv("HOME");
    return home && *home ? std::string(home) + "/Documents" : std::string();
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
    std::error_code ec;
    std::filesystem::create_directories(pathOf(d), ec);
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

} // namespace ps
