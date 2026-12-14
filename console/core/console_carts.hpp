#pragma once
namespace ember::console {
struct EmbeddedCart { const char* name; const char* src; int len; };
extern const EmbeddedCart kEmbeddedCarts[];
extern const int kEmbeddedCartCount;
}
