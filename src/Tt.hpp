#ifndef TT_HPP
#define TT_HPP

#include <atomic>
#include <cstring>
#include "Index.hpp"
#include "System.hpp"

class Tt {
public:
    static constexpr size_t minSize() { return 64; }
    static size_t maxSize() { return ::bit_floor(System::getAvailableMemory()); }

    Tt(size_t bytes) { setSize(bytes); }
    ~Tt() { free(); }

    constexpr size_t size() const { return size_; }
    void setSize(size_t bytes) { allocate(bytes); zeroFill(); }
    void newGame() { zeroFill(); }
    void endSearch(bool isDirty) { if (isDirty) { zeroed_ = false; } }
    void newSearch(bool isGo) {
        // cleanup between 'go' and 'perft' commands
        if (go_ != isGo) { go_ = isGo; newGame(); }
    }

    template <typename T>
    constexpr T* addr(Z z) const {
        return static_cast<T*>( addr<sizeof(T)>(z) );
    }

    template <size_t Align>
    void* prefetch(Z z) const {
        auto ptr = addr<Align>(z);
        __builtin_prefetch(ptr);
        return ptr;
    }

    template <typename T>
    T* prefetch(Z z) const {
        return static_cast<T*>( prefetch<sizeof(T)>(z) );
    }

private:
    void* allocated_{nullptr};
    size_t size_{0};
    bool zeroed_{false};
    bool go_{false}; // previous search was go or perft

    template <size_t Align>
    constexpr void* addr(Z z) const {
        static_assert (::isSingleton(Align));
        auto mask = (size_-1) ^ (Align-1);
        return static_cast<void*>( static_cast<char*>(allocated_) + (z & mask) );
    }

    Tt (const Tt&) = delete;
    Tt& operator= (const Tt&) = delete;

    void free() {
        if (size_) {
            System::freeAligned(allocated_);
            allocated_ = nullptr;
            size_ = 0;
        }
    }

    void zeroFill() {
        if (allocated_ && !zeroed_) {
            std::memset(allocated_, 0, size_);
            zeroed_ = true;
        }
    }

    void allocate(size_t bytes) {
        const auto minSize = this->minSize();
        auto size = ::bit_floor(std::max(bytes, minSize));

        if (size == size_) { return; }

        free();
        for (; size >= minSize; size >>= 1) {
            // 2MB align to trigger linux huge page support if possible
            auto allocated = System::allocateAligned(size, std::min<size_t>(size, 2*1024*1024));

            if (allocated) {
                allocated_ = allocated;
                size_ = size;
                zeroed_ = false;
                break;
            }

            io::error("failed to allocate ", std::to_string(size));
        }

        assert (size == size_);
    }
};
extern Tt the_tt;

template <size_t BitWidth>
class Age {
public:
    using _t = unsigned;

    static constexpr int bit_width() { return BitWidth; }
    static constexpr _t mask() { return ::mask<_t>(bit_width()); }

    constexpr Age () : v_{1} {}
    constexpr Age next() const { return Age{ static_cast<_t>(nextLut() >> (v_ * bit_width()) & mask()) }; }

    constexpr _t operator + () const { return v_; }
    constexpr bool is(Age age) const { assert (v_ != 0); return v_ == age.v_; }

    // isFresh() is true if entryAge == this or previous (i.e. entry.next() == this) and both != 0
    constexpr bool isFresh(Age entryAge) const {
        assert (v_ != 0);
        auto lut_index{ (entryAge.v_ << bit_width()) + this->v_ };
        return (freshLut() >> lut_index) & 1;
    }

    template <typename P, typename S>
    constexpr P pack(S shift) { return ::pack<P>(v_, shift); }

    template <typename T, typename S>
    static constexpr Age unpack(T packed, S shift) { return Age{::unpack(packed, shift, mask())}; }

private:
    _t v_;
    constexpr explicit Age (_t v) : v_{v} { assert (v <= mask()); }

    static constexpr auto nextLut() {
        constexpr auto next_lut_bit_width{ ::singleton(bit_width()) * bit_width() };
        static_assert(next_lut_bit_width <= 64, "bit_width() is too large for 64-bit nextLut");
        using next_lut_t = std::conditional_t<next_lut_bit_width >= 32, u64_t, u32_t>;

        next_lut_t result{};
        for (_t age = 0; age <= mask(); ++age) {
            _t next_age{ age == mask() ? 1 : age + 1 };
            result |= static_cast<next_lut_t>(next_age) << (age * bit_width());
        }
        return result;
    }

    static constexpr auto freshLut() {
        constexpr auto fresh_lut_bit_width{ ::singleton(2 * bit_width()) };
        static_assert(fresh_lut_bit_width <= 64, "TtAge::bit_width() is too large for 64-bit freshLut");
        using fresh_lut_t = std::conditional_t<fresh_lut_bit_width >= 32, u64_t, u32_t>;

        fresh_lut_t result{};
        for (_t entry_age = 1; entry_age <= mask(); ++entry_age) {
            _t next_entry_age = +Age{entry_age}.next();
            for (_t this_age = 1; this_age <= mask(); ++this_age) {
                if (entry_age == this_age || next_entry_age == this_age) {
                    auto lut_index{ (entry_age << bit_width()) + this_age };
                    result |= ::singleton<fresh_lut_t>(lut_index);
                }
            }
        }
        return result;
    }
};
using TtAge = Age<2>; // Valid age is [1, 2, 3]

class TtMeta {
public:
    std::atomic<node_count_t> writes = 0;
    std::atomic<node_count_t> reads = 0;
    std::atomic<node_count_t> hits = 0;
    std::atomic<node_count_t> collisions = 0;

private:
    TtAge age_;

public:
    void newGame() { age_ = {}; }
    void newSearch() { writes = 0; reads = 0; hits = 0; collisions = 0; }

    constexpr TtAge age() const { return age_; }
    constexpr void nextAge() { age_ = age_.next(); }
};
extern TtMeta the_ttMeta;

#endif
