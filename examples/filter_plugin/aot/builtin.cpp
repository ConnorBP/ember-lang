#include "aot_info.hpp"
extern const fp::aot::FilterInfo kAot_howl, kAot_cascade, kAot_prism, kAot_squelch;
namespace fp::aot {
const FilterInfo* const* builtinFilters(std::size_t* count) noexcept {
    static const FilterInfo* const all[4] = {&kAot_howl, &kAot_cascade, &kAot_prism, &kAot_squelch};
    if (count) *count = 4;
    return all;
}
}
