// faults_abi.cpp - the switch of the faults (core/window_internal.hpp) for tests in JavaScript: part of ew_faults.wasm only, which is never given away.
#include "window_internal.hpp"

// name null: all faults off. 1: there is such a fault.
EW_API int32_t ew_fault(const char* name, uint32_t len) {
    if (!name) { ember::window::ew_test_fault_clear(); return 1; }
    return ember::window::ew_test_fault(std::string(name, len).c_str(), true) ? 1 : 0;
}
