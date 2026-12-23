#include "fp_fs.hpp"

#include <cstdlib>
#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <shellapi.h>
#  include <shlobj.h>
#endif

namespace fp {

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
}
std::string documentsDir() {
    wchar_t buf[MAX_PATH + 1] = {0};
    // the folder Explorer shows as Documents, wherever it was moved (OneDrive's backup included)
    if (SHGetFolderPathW(nullptr, CSIDL_PERSONAL | CSIDL_FLAG_CREATE, nullptr, SHGFP_TYPE_CURRENT, buf) != S_OK) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, buf, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string s(std::size_t(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, buf, -1, &s[0], n, nullptr, nullptr);
    return s;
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

} // namespace fp
