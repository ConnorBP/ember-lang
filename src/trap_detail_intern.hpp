// An immortal table of trap-detail strings built at compile time of a module. Emitted code bakes the
// returned pointer into the module, so it must outlive every module (and every module's code buffer).
// The key set is bounded by the host's registered native names (never script text).
#pragma once
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace ember {

inline const char* intern_native_budget_detail(const std::string& native_name) {
    static std::mutex* mu = new std::mutex;
    static auto* table = new std::unordered_map<std::string, std::unique_ptr<std::string>>;
    std::lock_guard<std::mutex> lk(*mu);
    auto it = table->find(native_name);
    if (it == table->end()) {
        it = table->emplace(native_name, std::make_unique<std::string>(
                 "budget exceeded (work charged by native '" + native_name + "')")).first;
    }
    return it->second->c_str();
}

}  // namespace ember
