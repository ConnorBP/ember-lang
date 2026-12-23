// module_loader.hpp - loads a built .vst3 the way a music program does (the same loader as plugin_host, for the music host).
#pragma once

#include "vst3_abi.hpp"
#include "vst3_view_abi.hpp"

#include <string>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

using namespace Steinberg;
using namespace Steinberg::Vst;

struct Module {
#if defined(_WIN32)
    HMODULE h {nullptr};
#else
    void* h {nullptr};
#endif
    IPluginFactory* (PLUGIN_API *getFactory)() {nullptr};
    bool (*entry)(void*) {nullptr};
    bool (*exit)() {nullptr};
    std::string error;
    bool load(const std::string& path) {
        std::string file = path;
#if defined(_WIN32)
        {   // a bundle folder: Name.vst3\Contents\x86_64-win\Name.vst3
            const DWORD at = GetFileAttributesA(file.c_str());
            if (at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_DIRECTORY)) {
                std::string base = file; while (!base.empty() && (base.back() == '/' || base.back() == '\\')) base.pop_back();
                const std::size_t sl = base.find_last_of("/\\");
                file = base + "\\Contents\\x86_64-win\\" + (sl == std::string::npos ? base : base.substr(sl + 1));
            }
        }
        h = LoadLibraryA(file.c_str());
        if (!h) { error = "LoadLibrary failed, error " + std::to_string(GetLastError()); return false; }
        auto sym = [&](const char* n) { return reinterpret_cast<void*>(GetProcAddress(h, n)); };
        if (auto f = sym("InitDll")) initDll = reinterpret_cast<bool (*)()>(f);
        if (auto f = sym("ExitDll")) exit = reinterpret_cast<bool (*)()>(f);
#else
#if defined(__APPLE__)
        // a bundle: Contents/MacOS/<name>
        if (file.size() > 5 && file.substr(file.size() - 5) == ".vst3") {
            std::string base = file.substr(file.find_last_of('/') + 1); base = base.substr(0, base.size() - 5);
            file += "/Contents/MacOS/" + base;
        }
#endif
        h = dlopen(file.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!h) { const char* e = dlerror(); error = e ? e : "dlopen failed"; return false; }
        auto sym = [&](const char* n) { return dlsym(h, n); };
        const char* en = "ModuleEntry"; const char* ex = "ModuleExit";
#if defined(__APPLE__)
        en = "bundleEntry"; ex = "bundleExit";
#endif
        entry = reinterpret_cast<bool (*)(void*)>(sym(en));
        exit = reinterpret_cast<bool (*)()>(sym(ex));
#endif
        getFactory = reinterpret_cast<IPluginFactory* (PLUGIN_API *)()>(
#if defined(_WIN32)
            GetProcAddress(h, "GetPluginFactory"));
#else
            dlsym(h, "GetPluginFactory"));
#endif
        if (!getFactory) { error = "no GetPluginFactory"; return false; }
#if defined(_WIN32)
        if (initDll && !initDll()) { error = "InitDll returned false"; return false; }
#else
        if (entry && !entry(nullptr)) { error = "module entry returned false"; return false; }
#endif
        return true;
    }
#if defined(_WIN32)
    bool (*initDll)() {nullptr};
#endif
    void unload() {
        if (exit) exit();
#if defined(_WIN32)
        if (h) FreeLibrary(h);
#else
        if (h) dlclose(h);
#endif
        h = nullptr;
    }
};

