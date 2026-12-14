#pragma once
#include <cstdint>
namespace ember::console {
struct EmbeddedCart {
    const char* name;
    const char* src;
    int len;
    const uint8_t* icon;
    int icon_len;
};
extern const EmbeddedCart kEmbeddedCarts[];
extern const int kEmbeddedCartCount;
}
