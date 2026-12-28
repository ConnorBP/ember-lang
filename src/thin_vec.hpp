// thin_vec.hpp - two members of ThinInstr that are empty in nearly every instruction, each in the size of one pointer.
//
// A game has some 140,000 IR instructions; most are loads, adds and compares with no call arguments and no native name. With three std::vector and
// a std::string an instruction was 240 bytes, and lowering, checking and emitting a game was to a good part moving those bytes about. These two
// read and write like the std types they stand for (the calls the IR code makes of them), and an empty one is a null pointer.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <new>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace ember {

// A vector of small plain values (vreg numbers, offsets, pointers). The memory holds a header (count, room) and then the values.
template <class T>
class PtrVec {
    static_assert(std::is_trivially_copyable<T>::value && alignof(T) <= 8, "PtrVec holds plain values");
    struct Head { uint32_t n, cap; };
    static_assert(sizeof(Head) == 8, "the values start at a multiple of 8");
public:
    using value_type = T;
    using iterator = T*;
    using const_iterator = const T*;
    PtrVec() = default;
    PtrVec(std::initializer_list<T> l) { assign(l.begin(), l.size()); }
    PtrVec(const std::vector<T>& v) { assign(v.data(), v.size()); }
    PtrVec(const PtrVec& o) { assign(o.data(), o.size()); }
    PtrVec(PtrVec&& o) noexcept : p_(o.p_) { o.p_ = nullptr; }
    PtrVec& operator=(const PtrVec& o) { if (this != &o) assign(o.data(), o.size()); return *this; }
    PtrVec& operator=(PtrVec&& o) noexcept { std::swap(p_, o.p_); return *this; }
    PtrVec& operator=(std::initializer_list<T> l) { assign(l.begin(), l.size()); return *this; }
    ~PtrVec() { ::operator delete(p_); }

    size_t size() const { return p_ ? head()->n : 0; }
    size_t capacity() const { return p_ ? head()->cap : 0; }
    bool empty() const { return size() == 0; }
    T* data() { return p_ ? vals() : nullptr; }
    const T* data() const { return p_ ? vals() : nullptr; }
    T* begin() { return data(); }
    T* end() { return data() + size(); }
    const T* begin() const { return data(); }
    const T* end() const { return data() + size(); }
    T& operator[](size_t i) { return vals()[i]; }
    const T& operator[](size_t i) const { return vals()[i]; }
    T& back() { return vals()[size() - 1]; }
    const T& back() const { return vals()[size() - 1]; }
    T& front() { return vals()[0]; }
    const T& front() const { return vals()[0]; }

    void reserve(size_t n) { if (n > capacity()) grow(n); }
    void push_back(T v) {   // by value: v may be one of our own
        const size_t n = size();
        if (n == capacity()) grow(n ? n * 2 : 4);
        vals()[n] = v;
        head()->n = uint32_t(n + 1);
    }
    void pop_back() { --head()->n; }
    void clear() { if (p_) head()->n = 0; }
    void resize(size_t n, T v = T()) {
        const size_t old = size();
        if (n > capacity()) grow(n);
        for (size_t i = old; i < n; ++i) vals()[i] = v;
        if (p_) head()->n = uint32_t(n);
    }
    T* insert(const T* at, T v) { return insert(at, &v, &v + 1); }
    template <class It>
    T* insert(const T* at, It first, It last) {   // [first, last) must not lie in this vector
        const T* const b = data();
        const size_t i = size_t(std::distance(b, at)), n = size(), k = size_t(std::distance(first, last));
        if (k == 0) return data() + i;
        if (k > UINT32_MAX || n > UINT32_MAX - k) throw std::bad_alloc();   // (n + k must not wrap)
        if (n + k > capacity()) grow(std::max(n + k, n * 2));
        T* d = vals();
        std::memmove(d + i + k, d + i, (n - i) * sizeof(T));
        std::copy(first, last, d + i);
        head()->n = uint32_t(n + k);
        return d + i;
    }
    T* erase(const T* at) { return erase(at, at + 1); }
    T* erase(const T* first, const T* last) {
        const T* const b = data();
        const size_t i = size_t(std::distance(b, first)), k = size_t(std::distance(first, last)), n = size();
        if (k == 0) return data() + i;
        T* d = vals();
        std::memmove(d + i, d + i + k, (n - i - k) * sizeof(T));
        head()->n = uint32_t(n - k);
        return d + i;
    }
    operator std::vector<T>() const { return std::vector<T>(begin(), end()); }
    friend bool operator==(const PtrVec& a, const PtrVec& b) { return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin()); }
    friend bool operator!=(const PtrVec& a, const PtrVec& b) { return !(a == b); }

private:
    void* p_ = nullptr;
    Head* head() { return static_cast<Head*>(p_); }
    const Head* head() const { return static_cast<const Head*>(p_); }
    T* vals() { return reinterpret_cast<T*>(static_cast<char*>(p_) + sizeof(Head)); }
    const T* vals() const { return reinterpret_cast<const T*>(static_cast<const char*>(p_) + sizeof(Head)); }
    void grow(size_t cap) {
        if (cap > UINT32_MAX || cap > (SIZE_MAX - sizeof(Head)) / sizeof(T)) throw std::bad_alloc();
        void* q = ::operator new(sizeof(Head) + cap * sizeof(T));
        const size_t n = size();
        if (n) std::memcpy(static_cast<char*>(q) + sizeof(Head), vals(), n * sizeof(T));
        ::operator delete(p_);
        p_ = q;
        *head() = Head{uint32_t(n), uint32_t(cap)};
    }
    void assign(const T* v, size_t n) {   // v does not lie in this vector
        if (n > capacity()) {   // the old contents are not wanted: a new block first (a failure leaves this vector as it was), then the old one goes
            PtrVec fresh;
            fresh.grow(n);
            fresh.head()->n = 0;
            std::swap(p_, fresh.p_);
        }
        if (n) std::memcpy(vals(), v, n * sizeof(T));
        if (p_) head()->n = uint32_t(n);
    }
};

// A string that is empty in nearly every place it stands. Reads as a const std::string&.
class RareString {
public:
    RareString() = default;
    RareString(const std::string& s) { *this = s; }
    RareString(const char* s) { *this = s; }
    RareString(const RareString& o) { *this = o.str(); }
    RareString(RareString&&) noexcept = default;
    RareString& operator=(const RareString& o) { return *this = o.str(); }
    RareString& operator=(RareString&&) noexcept = default;
    RareString& operator=(const std::string& s) {
        if (s.empty()) p_.reset();
        else if (p_) *p_ = s;
        else p_ = std::make_unique<std::string>(s);
        return *this;
    }
    RareString& operator=(const char* s) { return *this = std::string(s); }
    const std::string& str() const { static const std::string none; return p_ ? *p_ : none; }
    operator const std::string&() const { return str(); }
    bool empty() const { return !p_ || p_->empty(); }
    size_t size() const { return p_ ? p_->size() : 0; }
    const char* data() const { return str().data(); }
    const char* c_str() const { return str().c_str(); }
    void clear() { p_.reset(); }
    friend bool operator==(const RareString& a, const RareString& b) { return a.str() == b.str(); }
    friend bool operator==(const RareString& a, const std::string& b) { return a.str() == b; }
    friend bool operator==(const std::string& a, const RareString& b) { return a == b.str(); }
    friend bool operator==(const RareString& a, const char* b) { return a.str() == b; }
    friend bool operator!=(const RareString& a, const RareString& b) { return !(a == b); }
    friend bool operator!=(const RareString& a, const std::string& b) { return !(a == b); }
    friend bool operator!=(const RareString& a, const char* b) { return !(a == b); }
    friend std::string operator+(const std::string& a, const RareString& b) { return a + b.str(); }
    friend std::string operator+(const char* a, const RareString& b) { return a + b.str(); }
    friend std::string operator+(const RareString& a, const std::string& b) { return a.str() + b; }
    friend std::string operator+(const RareString& a, const char* b) { return a.str() + b; }

private:
    std::unique_ptr<std::string> p_;
};

}  // namespace ember
