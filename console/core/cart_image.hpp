// cart_image.hpp - the checked and lowered form of a cart as bytes, so that a later start of an unchanged cart need not read, check and lower its text again
// (docs/planning/plan_LONG_LAND.md 6.5, "compiling the cart at its start"). No machine code is in it: the functions are emitted at every start as ever.
//
// The bytes are written from a module that was just compiled and read back into the same structures: every field the emitters, the interpreter and the console read, types and strings as
// numbers of two tables, natives by their name. Who stores the bytes and vouches for them is the host (console/native/cart_store.hpp: a keyed checksum that only this device and this very program can
// make). The reader trusts nothing all the same: every number is bounded by what is left, every index by its table, a loop of types cannot be written down, and the functions go
// through the same check before they are emitted as freshly lowered ones. Whatever does not fit ends in `bad`, and the cart is compiled from its text.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "ast.hpp"
#include "sema.hpp"
#include "thin_ir.hpp"

// The web module has them too (docs/planning/plan_WEB_RUNTIME.md, 7), but the page does the keeping. The JavaScript form of it, for browsers without WebAssembly's
// exceptions, does without this code.
#if (defined(__EMSCRIPTEN__) && !defined(EMBER_CONSOLE_NO_WASM_CARTS)) || (!defined(__EMSCRIPTEN__) && !defined(EMBER_WASM_INTERP))
#define EMBER_CART_IMAGES 1
#endif

#if defined(EMBER_CART_IMAGES)
namespace ember::console {

constexpr uint32_t kCartImageFormat = 1;   // raised with every change of what the bytes mean (they are also bound to the build of the program)

class ImageWriter {
public:
    explicit ImageWriter(const std::unordered_map<std::string, NativeSig>& natives) : natives_(natives) {}
    void u8(uint8_t v) { out_.push_back(v); }
    void num(uint64_t v) { while (v >= 128) { out_.push_back(uint8_t(v) | 128); v >>= 7; } out_.push_back(uint8_t(v)); }
    void snum(int64_t v) { num((uint64_t(v) << 1) ^ uint64_t(v >> 63)); }
    void f64(double v) { const uint8_t* p = reinterpret_cast<const uint8_t*>(&v); out_.insert(out_.end(), p, p + 8); }
    void u64(uint64_t v) { const uint8_t* p = reinterpret_cast<const uint8_t*>(&v); out_.insert(out_.end(), p, p + 8); }
    void str(const std::string& s);
    void type(const Type* t) { num(type_index(t)); }   // 0: none
    void bytes(const std::vector<uint8_t>& v);          // runs of zeros are short (a globals block is mostly zeros)
    void fns(const std::vector<ThinFunction>& v);
    void fns_begin(); void fns_one(const ThinFunction& f); void fns_end();   // the same, for a host that cannot wait for all of them at once
    void structs(const StructLayoutTable& t);
    bool ok() const { return why_.empty(); }
    const std::string& why() const { return why_; }
    void refuse(const std::string& why) { if (why_.empty()) why_ = why; }
    std::vector<uint8_t> finish();                      // head, strings, types, what was written

private:
    uint64_t type_index(const Type* t);
    void fn(const ThinFunction& f);
    const std::unordered_map<std::string, NativeSig>& natives_;
    std::vector<uint8_t> out_, before_;                 // before_: what was written before the functions, while they are
    std::vector<size_t> fn_len_;
    std::vector<std::string> strings_;
    std::unordered_map<std::string, uint64_t> string_at_;
    std::vector<std::string> types_;                    // each type's own bytes
    std::unordered_map<std::string, uint64_t> type_at_;
    std::unordered_map<const Type*, uint64_t> type_ptr_;
    std::string why_;
};

class ImageReader {
public:
    ImageReader(const uint8_t* p, size_t n) : p_(p), end_(p + n) {}
    bool open();                                        // the head and the two tables
    void bind(const std::unordered_map<std::string, NativeSig>& natives);   // before fns(): the natives this program has
    bool bad() const { return bad_; }
    bool at_end() const { return !bad_ && p_ == end_; }
    void fail() { bad_ = true; p_ = end_; }
    uint8_t u8() { if (p_ >= end_) { fail(); return 0; } return *p_++; }
    uint64_t num();
    int64_t snum() { const uint64_t v = num(); return int64_t(v >> 1) ^ -int64_t(v & 1); }
    int32_t i32() { const int64_t v = snum(); if (v < INT32_MIN || v > INT32_MAX) { fail(); return 0; } return int32_t(v); }
    uint32_t u32() { const uint64_t v = num(); if (v > UINT32_MAX) { fail(); return 0; } return uint32_t(v); }
    double f64();
    uint64_t u64();
    size_t count(size_t least = 1);                     // a number of things of at least `least` bytes each: never more than what is left can hold
    const std::string& str();
    const Type* type();
    std::shared_ptr<Type> type_ref();
    bool bytes(std::vector<uint8_t>& v, size_t most);
    bool fns(std::vector<ThinFunction>& v, int threads, size_t most_instrs);
    bool structs(StructLayoutTable& t);
    std::vector<std::shared_ptr<Type>> take_types() { return std::move(types_); }   // the module keeps them: everything points into them

private:
    ImageReader(const ImageReader& o, const uint8_t* p, const uint8_t* e) : p_(p), end_(e), shared_(&o) {}
    bool fn(ThinFunction& f);
    const std::vector<std::string>& strings() const { return shared_ ? shared_->strings_ : strings_; }
    const std::vector<std::shared_ptr<Type>>& types() const { return shared_ ? shared_->types_ : types_; }
    void* native_at(size_t i) const { const std::vector<void*>& v = shared_ ? shared_->native_ : native_; return i < v.size() ? v[i] : nullptr; }
    const uint8_t* p_;
    const uint8_t* end_;
    bool bad_ = false;
    const ImageReader* shared_ = nullptr;               // a reader of one function reads the tables of the whole
    std::vector<std::string> strings_;
    std::vector<void*> native_;                         // for each string the native of that name, or null
    std::vector<std::shared_ptr<Type>> types_;
};

// Where a host keeps such bytes. get: the bytes that belong to exactly this text and these switches, or nothing (called on the thread that loads); put: may fail without a word (called on a thread
// of its own, while the cart already runs; after a hot swap the image of the cart before may still be on its way, so a store must bear get and put from several threads at once).
struct CartImageStore {
    virtual ~CartImageStore() = default;
    virtual bool get(const std::string& src, const std::string& switches, std::vector<uint8_t>& out) = 0;
    virtual void put(const std::string& src, const std::string& switches, std::vector<uint8_t>&& bytes) = 0;
};
void set_cart_image_store(CartImageStore* s);   // null (the default): none, every cart is compiled from its text. Waits until the image that is being written is done with the store of before
void wait_cart_image();                         // until the image of the running cart is written
#if defined(__EMSCRIPTEN__)
// The web page keeps images itself (web/console/page_load.js). It offers one for the next load only, and has the one of the running game made in pieces, beside the game.
uint8_t* image_buffer(int n);                   // put an image here (what image_made gave); null: too large
int image_step(int max_ms);                     // works for so long (at least one piece); 0: goes on at the next call, more: done, the length of image_made(), -1: this game has none
const uint8_t* image_made();
void image_drop();                              // the page has its copy
bool image_used();                              // the running game came from its image
#endif

}  // namespace ember::console
#endif
