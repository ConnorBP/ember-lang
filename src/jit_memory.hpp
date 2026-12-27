// ember executable-memory allocator.
// docs/spec/CODEGEN_SPEC.md Section jit_memory: W^X - VirtualAlloc RW, copy code,
// VirtualProtect to RX. The page is never simultaneously writable and
// executable (v0.4 hardening, red-team V5 mitigation: a write primitive
// that ever lands in a JIT page must not also be an execute page).
//
// Two-phase API for callers that must patch the bytes after copy but
// before execution (e.g. em_loader applies load-time relocations into the
// page): alloc_executable_rw() returns an RW page; seal_executable() flips
// it to RX and freezes it. finalize-time callers with no post-copy patches
// use alloc_executable() (the one-shot RW->memcpy->RX convenience).
#pragma once
#include <cstdint>
#include <cstddef>
#include <vector>

namespace ember {

// One-shot: allocate RW, copy `code`, flip to RX, return the executable
// pointer. Use when no post-copy patching is needed (e.g. engine finalize).
void* alloc_executable(const std::vector<uint8_t>& code);

// Two-phase: allocate RW + copy `code`, return a WRITABLE (not yet
// executable) pointer. Caller patches bytes (relocs), then calls
// seal_executable() to flip RX. Returns nullptr on alloc/copy failure.
void* alloc_executable_rw(const std::vector<uint8_t>& code);
// The same without the copy: `size` writable zero bytes (rounded up to whole pages).
void* alloc_executable_rw(size_t size);
// alloc_executable_rw(size) for the code of many functions at once, with the memory failsafe's check first (as alloc_executable does).
void* alloc_executable_image(size_t size);
// Flip a page from alloc_executable_rw to EXECUTE_READ (W^X seal). Returns
// false on VirtualProtect failure (caller should free_executable the page).
bool  seal_executable(void* ptr, size_t size);

// Frees an allocation returned by alloc_executable / alloc_executable_rw.
void  free_executable(void* ptr);

// RAII owner for a page between alloc_executable_rw and seal_executable.
// Any early return or exception on the patch path (relocation errors,
// bad_alloc, a throwing validator) would otherwise leak a mapped WRITABLE
// page and, on Apple Silicon, leave the calling thread in MAP_JIT
// write-enabled mode (alloc_rw flips pthread_jit_write_protect_np(0)). The
// destructor of a still-owned page first restores W^X (seal, which also flips
// the thread back to execute mode) and then frees it. seal() flips the page to
// RX; release() hands the (sealed) page to the caller.
class ScopedExecPage {
public:
    explicit ScopedExecPage(const std::vector<uint8_t>& code)
        : page_(alloc_executable_rw(code)), size_(code.size()) {}
    ScopedExecPage(void* writable_page, size_t size) : page_(writable_page), size_(size) {}   // takes over a page not sealed yet
    ~ScopedExecPage() { reset(); }
    ScopedExecPage(const ScopedExecPage&) = delete;
    ScopedExecPage& operator=(const ScopedExecPage&) = delete;

    void* get() const noexcept { return page_; }
    explicit operator bool() const noexcept { return page_ != nullptr; }
    bool sealed() const noexcept { return sealed_; }
    // W^X seal (RW -> RX). Returns false on failure (the page stays owned and
    // is freed by the destructor).
    bool seal() {
        if (!page_) return false;
        if (!sealed_) sealed_ = seal_executable(page_, size_);
        return sealed_;
    }
    // Disown and return the page (the caller now frees it via free_executable).
    void* release() noexcept { void* p = page_; page_ = nullptr; return p; }
    void reset() noexcept {
        if (!page_) return;
        if (!sealed_) (void)seal_executable(page_, size_);   // restore W^X state first
        free_executable(page_);
        page_ = nullptr;
    }

private:
    void* page_ = nullptr;
    size_t size_ = 0;
    bool sealed_ = false;
};

} // namespace ember
