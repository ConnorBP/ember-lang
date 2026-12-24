#include "aot_info.hpp"
extern const fp::aot::FilterInfo kAot_howl, kAot_cascade, kAot_prism, kAot_squelch, kAot_reverb_room, kAot_bus_glue;
namespace fp::aot {
const FilterInfo* const* builtinFilters(std::size_t* count) noexcept {
    static const FilterInfo* const all[6] = {&kAot_howl, &kAot_cascade, &kAot_prism, &kAot_squelch,
                                             &kAot_reverb_room, &kAot_bus_glue};
    if (count) *count = 6;
    return all;
}
}
