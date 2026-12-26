#pragma once
#include <cstdint>
namespace ember::console {
struct EmbeddedCart {
    const char* name;
    const char* src;
    int len;
    const uint8_t* icon;
    int icon_len;
    // 0: src holds the whole text. Else the text lives outside the program (the web module: the page fetches it) and src holds only its
    // first bytes, enough for the @cart.* header, len their number; full_len is the length of the whole text.
    int full_len;
};
extern const EmbeddedCart kEmbeddedCarts[];
extern const int kEmbeddedCartCount;
}
