#ifndef TT_HPP
#define TT_HPP

#include <atomic>
#include "System.hpp"
#include "Index.hpp"
#include "Score.hpp"

class Tt {
public:
    static constexpr size_t minSize() { return 64; }
    static size_t maxSize() { return ::bit_floor(System::getAvailableMemory()); }

    Tt(size_t bytes) { setSize(bytes); }
    ~Tt() { free(); }

    constexpr size_t size() const { return size_; }
    void setSize(size_t bytes) { allocate(bytes); zeroFill(); }
    void newGame() { zeroFill(); }
    void newSearch(bool isDirty, bool isGo) {
        if (isDirty) { zeroed_ = false; }

        // cleanup between 'go' and 'perft' commands
        if (go_ != isGo) {
            go_ = isGo;
            newGame();
        }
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

    constexpr _t operator + () const { return v_; }

    static constexpr int bit_width() { return BitWidth; }
    static constexpr _t mask() { return ::mask<_t>(bit_width()); }

private:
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

    // isFresh() is true if entryAge == this or previous (i.e. entry.next() == this) and both != 0
    constexpr bool isFresh(Age entryAge) const {
        assert(isAny());
        auto lut_index{ (entryAge.v_ << bit_width()) + this->v_ };
        return (freshLut() >> lut_index) & 1;
    }

public:
    constexpr Age () : v_{1} {}
    constexpr Age next() const { return Age{ static_cast<_t>(nextLut() >> (v_ * bit_width()) & mask()) }; }

    constexpr bool isNone() const { return v_ == 0; }
    constexpr bool isAny() const { return !isNone(); }
    constexpr bool isSame(Age age) const { assert(isAny()); return v_ == age.v_; }

    constexpr auto weight(Age entryAge) const { return isFresh(entryAge) << (Ply::bit_width()+1); }

    template <typename P, typename S>
    constexpr P pack(S shift) { return ::pack<P>(v_, shift); }

    template <typename T, typename S>
    static constexpr Age unpack(T packed, S shift) { return Age{::unpack(packed, shift, mask())}; }

private:
    _t v_;

    constexpr explicit Age (_t v) : v_{v} { assert (v <= mask()); }
};
using TtAge = Age<2>; // Valid age is [1, 2, 3]

class TtMeta {
public:
    std::atomic<node_count_t> reads = 0;
    std::atomic<node_count_t> writes = 0;
    std::atomic<node_count_t> hits = 0;
    std::atomic<node_count_t> collisions = 0;

private:
    TtAge age_;

public:
    void newGame() { age_ = {}; }
    void newSearch() { reads = 0; writes = 0; hits = 0; collisions = 0; }

    constexpr TtAge age() const { return age_; }
    constexpr void nextAge() { age_ = age_.next(); }
};
extern TtMeta the_ttMeta;

struct TtRecord;

// 8 byte
class TtEntry {
    using _t = u64_t;

    enum {
        ShiftZLow  = 0, // lowest 3 Zobrist check bits, which are not used in bucket addressing (Align = 8 bytes)
        ShiftDraft = 3, // not used in detection
        ShiftScore = ShiftDraft + Ply::bit_width(), // not used in detection (only mate distance validation)
        ShiftEval  = ShiftScore + Score::bit_width(), // very strong when inCheck
        ShiftMove  = ShiftEval  + Eval::bit_width(), // strong collision detection, except CanBeKiller bit
        ShiftBound = ShiftMove  + TtMove::bit_width(), // 1/4 chance of detection
        ShiftZMid  = ShiftBound + Bound::bit_width(), // middle Zobrist check bit
        ShiftAge   = ShiftZMid  + 1, // 1/4 chance of detection
        ShiftZHigh = ShiftAge   + TtAge::bit_width(), // start of upper 11 Zobrist check bits
    };
    static_assert(ShiftZHigh <= 64, "TtEntry fields exceed 64 bits");

#ifndef NDEBUG
    union {
        _t v_;
        struct PACKED {
            Z::_t zlo       : ShiftDraft; // 3 bits (0 on match)
            Ply::_t draft   : Ply::bit_width();
            Score::_t score : Score::bit_width();
            Eval::_t eval   : Eval::bit_width();
            Square::_t to   : Square::bit_width();
            Square::_t from : Square::bit_width();
            CanBeKiller killer : 1;
            Bound::_t bound : Bound::bit_width();
            Z::_t zmid      : 1; // 0 on match
            TtAge::_t age   : TtAge::bit_width();
            Z::_t zhi       : (64 - ShiftZHigh); // 0 on match
        } u;
    };
    static_assert (sizeof(u) == sizeof(v_));
#else
    _t v_;
#endif

    enum : _t {
        ZEncodeMask = ~(::mask<_t>(ShiftEval) ^ ::mask<_t>(ShiftDraft)),
        ZKeyMask    = ~(::mask<_t>(ShiftZHigh) ^ ::singleton<_t>(ShiftZMid) ^ ::mask<_t>(ShiftDraft)),
        ZSubFields = (3ULL << ShiftBound) | (3ULL << ShiftAge),
        ZSubOne    = (1ULL << ShiftBound) | (1ULL << ShiftAge),
        ZSubBorrow = (4ULL << ShiftBound) | (4ULL << ShiftAge),
    };

    constexpr explicit TtEntry(_t v) : v_{v} {}

public:
    constexpr TtEntry () : v_{0} {}

    constexpr TtEntry (
        Eval _eval,
        Score _score,
        Ply ply,
        Bound _bound,
        Ply _draft,
        TtMove _ttMove
    ) : v_{
          _ttMove.pack<_t>(ShiftMove)
        | _eval.pack<_t>(ShiftEval)
        | _score.tt(ply).pack<_t>(ShiftScore)
        | _bound.pack<_t>(ShiftBound)
        | _draft.pack<_t>(ShiftDraft)
        | the_ttMeta.age().pack<_t>(ShiftAge)
    } {
        static_assert (sizeof(TtEntry) == sizeof(u64_t));

        assert (score(0_ply) == _score.tt(ply));
        assert (bound().is(_bound));
        assert (draft() == _draft);
        assert (the_ttMeta.age().isSame(age()));
        assert (ttMove() == _ttMove);
        assert (*eval() == *_eval);
    }

    //TRICK: check hash key bits, bound().isAny() and age.isAny() in one conditional
    constexpr bool isHit() const { return ((v_ & ZKeyMask) | (((v_ & ZSubFields) - ZSubOne) & ZSubBorrow)) == 0; }

    // replacement weight, the higher the more valuable entry
    constexpr int weight() const { return the_ttMeta.age().weight(age()) + bound().weight() + +draft(); }

    constexpr Eval eval() const { return Eval::unpack(v_, ShiftEval); }
    constexpr Score score(Ply ply) const { return Score::unpack(v_, ShiftScore).fromTt(ply); }
    constexpr Bound bound() const { return Bound::unpack(v_, ShiftBound); }
    constexpr TtAge age() const { return TtAge::unpack(v_, ShiftAge); }
    constexpr Ply draft() const { return Ply::unpack(v_, ShiftDraft); }
    constexpr TtMove ttMove() const { return TtMove::unpack(v_, ShiftMove); }

    constexpr bool isOk(bool inCheck, Ply ply) const {
        return (inCheck ? eval().isNone() : eval().isAny()) && score(ply).isAny();
    }

    void refresh(TtEntry* p_ttEntry, Z z) {
        auto metaAge = the_ttMeta.age();
        if (!metaAge.isSame(age())) {
            v_ ^= age().pack<_t>(ShiftAge); // clear previous
            v_ |= metaAge.pack<_t>(ShiftAge); // set new value
            write(p_ttEntry, z);
        }
    }

    static TtEntry read(TtEntry* p_ttEntry, Z z) {
        ++the_ttMeta.reads;
        _t raw = std::bit_cast<std::atomic<_t>*>(p_ttEntry)->load(std::memory_order_relaxed);
        return TtEntry{ raw ^ (z & ZEncodeMask) };
    }

    void write(TtEntry* p_ttEntry, Z z) const {
        _t raw = this->v_ ^ (z & ZEncodeMask);
        std::bit_cast<std::atomic<_t>*>(p_ttEntry)->store(raw, std::memory_order_relaxed);
        ++the_ttMeta.writes;
    }

    static constexpr TtRecord probe(TtEntry* p_ttEntry, Z z);
};

struct TtRecord { TtEntry ttEntry; TtEntry* p_ttEntry; bool ttHit; };
constexpr TtRecord TtEntry::probe(TtEntry* p_ttEntry, Z z) {
    // direct entry
    auto ttEntry = read(p_ttEntry, z);
    if (ttEntry.isHit()) { return {ttEntry, p_ttEntry, true}; }

    // other entry
    auto p_ttEntry2 = std::bit_cast<TtEntry*>(std::bit_cast<std::uintptr_t>(p_ttEntry) ^ sizeof(TtEntry));
    auto ttEntry2 = read(p_ttEntry2, z);
    if (ttEntry2.isHit()) { return {ttEntry2, p_ttEntry2, true}; }

    // overwrite the only non fresh entry or shallower or direct
    //TRICK: zeroed entry is never fresh
    if (ttEntry.weight() <= ttEntry2.weight()) {
        return {ttEntry, p_ttEntry, false};
    } else {
        return {ttEntry2, p_ttEntry2, false};
    }
}

#endif
