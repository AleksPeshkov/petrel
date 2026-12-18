#ifndef HISTORY_HPP
#define HISTORY_HPP

#include "io.hpp"
#include "Index.hpp"
#include "Score.hpp"

/**
 * Inserts unique non empty `value` to position `Pos` in the array.
 *
 * Behavior:
 * - Insert at `Pos`, shifting elements in [Pos, gap) right by one,
 *   where `gap` is the first empty slot (`{}`) in [Pos, Size-1). If no gap exists,
 *   shifts [Pos, Size-1) right, evicting the last element.
 * - If `value` is already present at [0, `Pos`]: do nothing (already prioritized).
 * - If `value` is already present at index > `Pos`: remove it before inserting again at correct `Pos`
 *
 * @tparam Pos Target position (must be < Size)
 * @tparam value_type Element type (must support `operator==` and contextually convertible to `bool`)
 * @tparam Size   Array size
 * @param arr  Array to update
 * @param value  Value to insert
 */
template <size_t Pos = 0, typename value_type, size_t Size>
constexpr void insert_unique_pos(std::array<value_type, Size>& arr, value_type value) {
    static_assert(Pos < Size, "Insert position must be within bounds");
    assert(value);

    const auto begin = arr.begin();
    const auto end = arr.end();
    const auto pos = begin + Pos;

    auto found = std::find_if(begin, end, [&](value_type v) { return v == value; });
    if (found != end) {
        if (found < pos + 1) { return; } // already present at correct position
        *found = value_type{}; // remove duplication at wrong position
    }

    if (pos != end - 1) {
        // find nearest right empty slot in [pos, end-1) — this also marks start of "gap"
        auto gap = std::find_if(pos, end - 1, [](value_type v) { return !static_cast<bool>(v); });
        if (pos != gap) {
            // preserve more valuable left entries by filling empty gaps or by evicting last entry
            std::copy_backward(pos, gap, gap + 1);
        }
    }

    *pos = value;
}

/**
 * Inserts non empty `value` to an early position in the array, preserving uniqueness and compactness.
 * - Inserts at `Pos` or the first empty slot in [0, Pos).
 * - If `value` is already present in [0, Pos): no action (already prioritized).
 * - if `value` is found elsewhere: removes it (marks as empty) so it can be reinserted early.
 * - If no empty slot exists in [0, Pos]: inserts at `Pos`, shifting [Pos, end-1] right (last element dropped).
 *
 * This ensures:
 * - No duplicates,
 * - No empty gaps from the beginning,
 *
 * @tparam Pos  Maximum target index for insertion (must be < Size)
 * @tparam value_type Element type (must support `operator==` and be contextually convertible to `bool`)
 * @tparam Size Array size
 * @param arr   Array to update
 * @param value Value to insert
 */
template <size_t Pos = 0, typename value_type, size_t Size>
constexpr void insert_unique_compact(std::array<value_type, Size>& arr, value_type value) {
    static_assert(Pos < Size, "Pos must be less than container size");
    assert(value); // value must be valid

    const auto begin = arr.begin();
    const auto end = arr.end();
    const auto pos = begin + Pos;

    auto found = std::find_if(begin, end, [&](value_type v) { return v == value; });
    if (found != end) {
        if (found <= pos) { return; } // already present at correct position
        *found = value_type{}; // remove duplication at wrong position
    }

    // find first empty slot from the begining till last by one element
    auto gap = std::find_if(begin, end - 1, [](value_type v) { return !static_cast<bool>(v); });
    if (gap <= pos) {
        *gap = value;
        return;
    }

    // preserve more valuable left entries till the first gap or by evicting last entry
    std::copy_backward(pos, gap, gap + 1);
    *pos = value;
}


enum deep_node_enum : u8_t { ShallowNode, DeepNode };
struct DeepNodeIndex : Index<DeepNodeIndex, 2, deep_node_enum> {
    constexpr DeepNodeIndex (_t i) : Index{i} {}
    explicit operator bool () const { return v_ == DeepNode; }
};

enum continuation_move_enum { Counter, Followup };
struct ContIndex : Index<ContIndex, 2, continuation_move_enum> {
    constexpr ContIndex (_t i) : Index{i} {}
};

// Continuation Move table, counter and followup moves together (for cache locality)
template<int _Size>
class CACHE_ALIGN ContMoves {
public:
    static constexpr int Size = _Size;
    struct BucketIndex : Index<BucketIndex, Size> { explicit constexpr BucketIndex (int v) : Index<BucketIndex, Size>{v} {} };

private:
    using _t = array<Move, Color, MoveType, Square, Square, ContIndex, DeepNodeIndex, BucketIndex>;
    _t v_;

public:
    constexpr Move get(DeepNodeIndex deepNode, ContIndex ci, BucketIndex n, Color color, Move move) const {
        assert (move.isAny());
        return v_[color][move.moveType()][move.from()][move.to()][ci][deepNode][n];
    }

    template <size_t Pos = 0>
    constexpr void set(DeepNodeIndex deepNode, ContIndex ci, Color color, Move move, Move bestMove) {
        assert (move.isAny()); assert (bestMove.isAny());
        ::insert_unique_compact<Pos>(v_[color][move.moveType()][move.from()][move.to()][ci][ShallowNode], bestMove);
        if (deepNode) {
            ::insert_unique_compact<Pos>(v_[color][move.moveType()][move.from()][move.to()][ci][DeepNode], bestMove);
        }
    }
};

class CACHE_ALIGN PrincipalVariation {
    // max moves for plies 0..63: 1 + 2 + ... + 64 = 2080, plus 1 for first unallocated sentinel
    static constexpr auto triangularArraySize = Ply::size() * (Ply::size()+1) / 2 + 1;
    struct PvIndex : ::Index<PvIndex, triangularArraySize, i16_t> { constexpr PvIndex (_t v = 0) : Index{v} {} };

// principal (best) variation:

    Score pvScore_; // latest iteration PV root score
    Ply pvDepth_; // latest iteration PV depth
    bool pvFollowing_{false}; // follow previous PV at the beginning of each iteration

    Ply pvHorizonPly_; // last allocated ply (0..63); pvIndex_[pvHorizonPly_] points to first unallocated move
    array<PvIndex, Ply> pvIndex_; // ply moves located at pv_[pvIndex_[ply-1] .. pvIndex[ply]); ply == 0 starts at pv_[0]
    array<Move, PvIndex> pv_; // allocated [0 .. pvIndex_[pvHorizonPly_])

// shadow (second best) variation:
    static constexpr auto shadowArraySize = Ply::size() * (Ply::size()+1) / 2;
    struct SvIndex : ::Index<SvIndex, shadowArraySize, i16_t> {
        constexpr SvIndex(_t v = 0) : Index{v} {}
        using Index::operator +;
        SvIndex operator + (Ply ply) const { return v_ + +ply; }
    };
    static constexpr SvIndex svIndex(Ply ply) {
        const int p = +ply;
        const int n = Ply::size();
        return static_cast<SvIndex::_t>(p * (2 * n - p + 1) / 2);
    }

    Ply svHorizonPly_;
    array<Score, Ply> svScore_;
    array<Ply, Ply> svDepth_;
    array<Ply, Ply> svSize_;
    array<Move, SvIndex> sv_; // triangular shadow variations

public:
    PrincipalVariation () { newGame(); }

    constexpr void assertOk() const {
        assert (size() >= 1_ply);
        assert (pvScore_.isOk());
        assert (pvIndex_[{}] >= PvIndex{1});

        // Root move can only be empty when PV is completely uninitialized (no score, depth 0)
        assert (pv_[{}].isAny() || (pvScore_.isNone() && size() == 1_ply && pvDepth_.isNone()));

        // Any non-zero depth requires a valid root move and score
        assert ((pv_[{}].isAny() && pvScore_.isAny()) || pvDepth_.isNone());

        // Every move in the root PV chunk [0 .. size()) must be valid when root move is present
        if (pv_[{}].isAny()) {
            for (Ply p{}; p < size(); ++p) {
                assert (pv_[{*p}].isAny());
            }
        }

        // Triangular index monotonicity across active PV horizon [0 .. horizonPly_]
        for (Ply p; p < pvHorizonPly_; ++p) {
            assert (pvIndex_[p] < pvIndex_[p + 1_ply]);
        }
        assert (pvIndex_[pvHorizonPly_] <= PvIndex{triangularArraySize - 1});
    }

    // init with one-move PV or Move{} for clever optimization
    constexpr void newGame(Move rootMove = {}, Score rootScore = {}) {
        assert (rootMove.isAny() || rootScore.isNone());

        pvDepth_ = {};
        pvScore_ = rootScore;
        pvFollowing_ = false;

        pvHorizonPly_ = {};
        pvIndex_[{}] = {1};
        pv_[{}] = rootMove;

        svHorizonPly_ = {};
        svScore_[{}] = {};
        svSize_[{}] = {};
        svDepth_[{}] = {};

        assertOk();
    }

    [[nodiscard]] constexpr bool newIteration(Ply pvDepth) {
        pvFollowing_ = pvScore_.isAny();
        pvHorizonPly_ = {};
        if (pvDepth > svDepth_[{}]) { svSize_[{}] = {}; return false; }
        return true;
    }

    // update PV
    constexpr void clear(Ply childPly) {
        // PV horizon shrinking
        assert (childPly.isAny());
        auto parentPly = childPly-1_ply;
        if (pvHorizonPly_ > parentPly) { pvHorizonPly_ = parentPly; }
    }

    // update PV
    void set(Ply ply, Move plyBestMove) {
        assert (plyBestMove.isAny());
        assert (!pvFollowing_);

        // PV horizon growing case
        if (pvHorizonPly_ < ply) {
            auto free = pvIndex_[pvHorizonPly_];

            while (pvHorizonPly_ < ply-1_ply) {
                // allocate space for clever optimization
                pv_[free++] = {};
                // build frontier pvIndex invariant
                pvIndex_[++pvHorizonPly_] = free;
            }
            assert (pvHorizonPly_ == ply-1_ply);

            // frontier childPV is always empty
            pv_[free++] = plyBestMove;
            pvIndex_[++pvHorizonPly_] = free;
            assertOk();
            return;
        }
        assert (pvHorizonPly_ >= ply);

        // clever optimization, we always reserve space for ply move
        auto to{ ply.isNone() ? PvIndex{} : pvIndex_[ply-1_ply] };
        pv_[to++] = plyBestMove;

        if (pvHorizonPly_ == ply) {
            // childPly is horizonPly, so childPv is empty
            pvIndex_[pvHorizonPly_] = to;
            assertOk();
            return;
        }

        // PV horizon shrinking after childPv collapsing
        assert (pvHorizonPly_ > ply);
        pvHorizonPly_ = ply;

        auto from = pvIndex_[ply]; // childPv begin (childPly = ply+1)
        auto free = pvIndex_[ply+1_ply]; // childPv end (first unallocated move after childPv)
        assert (from < free);

        if (pv_[from].isNone()) {
            assert (+from + 1 == +free);
            // childPv is null move, rare case of empty childPV
            pvIndex_[pvHorizonPly_] = to;
            assertOk();
            return;
        }

        if (to == from) {
            // clever optimization, childPv already in place, no need to move pv_
            // childPV end becomes the first unallocated move
            pvIndex_[pvHorizonPly_] = free;
            assertOk();
            return;
        }
        assert (to < from);

        // rare case when we have to move pv_ content
        while (from < free) { pv_[to++] = pv_[from++]; }

        // moved childPV end becomes the first unallocated move
        pvIndex_[pvHorizonPly_] = to;
        assertOk();
    }

    constexpr void set(Ply depth) { pvDepth_ = depth; }
    constexpr void set(Score score) { pvScore_ = score; }
    constexpr Ply depth() const { return pvDepth_; }
    constexpr Score score(Ply ply = {}) const { return (+ply & 1) ? -pvScore_ : pvScore_; }

    constexpr Ply size() const { return Ply{ +pvIndex_[{}] }; } // root chunk size
    constexpr Move move(Ply ply = {}) const {
        assert (ply < size());
        auto move = pv_[{*ply}];
        assert (move.isAny() || ply.isNone());
        return move;
    }

    constexpr bool isFollowing() const { return pvFollowing_; }
    constexpr void stopFollowing() { pvFollowing_ = false; }

    constexpr Move followMove(Ply ply) {
        assert (pvFollowing_);
        assert (pvHorizonPly_.isNone());
        assert (ply < size());
        assertOk();

        pvFollowing_ = ply < size()-1_ply; // ensure next PV follow move exists
        auto move = this->move(ply);
        assert (move.isAny());
        return move;
    }

    constexpr bool canFollowShadow(Ply ply = {}) const {
        return ply >= svHorizonPly_ && (ply-svHorizonPly_) < svSize_[svHorizonPly_];
    }

    constexpr Move shadowMove(Ply ply) const {
        assert (canFollowShadow(ply));
        return sv_[svIndex(svHorizonPly_) + (ply-svHorizonPly_)];
    }

    constexpr Score shadowScore(Ply ply) const {
        assert (canFollowShadow(ply));
        const Ply relPly = ply - svHorizonPly_;
        return ((+relPly & 1) ? -svScore_[svHorizonPly_] : svScore_[svHorizonPly_]).fromPly(relPly);
    }

    void setShadow(Ply shadowPly, Ply shadowDepth) {
        assert (size() > shadowPly);
        svHorizonPly_ = {};
        pvDepth_ = svDepth_[{}] = shadowDepth;
        pvScore_ = score(shadowPly).fromPly(shadowPly);
        svScore_[{}] = pvScore_.toPly(0_ply);

        Ply to; PvIndex from{*shadowPly};
        while (from < pvIndex_[{}]) {
            pv_[{*to}] = pv_[from];
            sv_[svIndex({}) + to++] = pv_[from++];
        }
        assert (to == size() - shadowPly);
        svSize_[{}] = to;
        pvIndex_[{}] = {*svSize_[{}]};
        assertOk();
    }
};

template <int Size>
class RingIndex {
public:
    using _t = int;
private:
    _t v_;
public:
    static constexpr int size() { static_assert (Size >= 1); return Size; }
    static constexpr _t last() { return size() - 1; }

    constexpr RingIndex (_t v) : v_{v} { assertOk(); }
    constexpr int operator + () const { return v_; }

    constexpr bool isOk() const { return 0 <= v_ && v_ < size(); }
    constexpr void assertOk() const { assert (isOk()); }

    constexpr RingIndex operator + (int d) const { assert (d >= 0); _t r = v_ + d; return RingIndex{r < size() ? r : r - size()}; }
    constexpr RingIndex operator - (int d) const { assert (d >= 0); _t r = v_ - d; return RingIndex{r >= 0 ? r : r + size()}; }

    constexpr RingIndex& operator ++ () { v_ = v_ < last() ? v_ + 1 : 0; return *this; }
    constexpr RingIndex& operator -- () { v_ = v_ > 0 ? v_ - 1 : last(); return *this; }
    constexpr RingIndex operator ++ (int) { auto r = *this; ++(*this); return r; }
    constexpr RingIndex operator -- (int) { auto r = *this; --(*this); return r; }

    friend constexpr bool operator == (RingIndex a, RingIndex b) { return a.v_ == b.v_; }
};

class CACHE_ALIGN RepSide {
    friend class TestRepSide; // unit test version

    struct _t {
        Z z;
        ZHash zHash;
    };

    struct HisIndex : Index<HisIndex, 50> { constexpr HisIndex(_t v) : Index{v} {} };
    array<_t, HisIndex> his; // game history with duplicates removed to avoid redundant checks for 2-fold repetition
    ZHash hisZHash_;
    int hisCount_{0}; // number of history without duplicates ((only for unit tests)

    struct DupIndex : Index<DupIndex, 25> { constexpr DupIndex(_t v) : Index{v} {} };
    array<_t, DupIndex> dup; // only duplicate positions for true 3-fold repetition detection
    ZHash dupZHash_;
    int dupCount_{0}; // number of duplicants (only for unit tests)

    using RingIndex = ::RingIndex<50>; // 50 because of 50-move draw rule
    static constexpr RingIndex Last{RingIndex::last()};
    array<_t, RingIndex> ring; // ring buffer of all game history positions of the same side to move
    ZHash ringZHash_;
    int ringCount_{0}; // number of all game history positions (max 50)
    RingIndex last_{Last}; // last added position index

public:
    constexpr RepSide () {
        hisZHash_ = {};
        hisCount_ = 0;
        dupZHash_ = {};
        dupCount_ = 0;
        ringZHash_ = {};
        ringCount_ = 0;
        last_ = Last; //TRICK: ring buffer overflow will add first position to Index{0}
    }

    void push(Z z) {
        ++last_;
        ringCount_ = std::min(ringCount_+1, RingIndex::size());
        ring[last_].z = z;
        ring[last_].zHash = ringZHash_;
        ringZHash_ = ZHash{ringZHash_, z};
    }

    void normalize() {
        hisZHash_ = {};
        hisCount_ = 0;
        dupZHash_ = {};
        dupCount_ = 0;
        if (ringCount_ == 0) { return; }

        int hisFound = 0;
        int dupFound = 0;
        {
            ZHash hisZHash;
            ZHash dupZHash;
            for (int i = 0; i < ringCount_; ++i) {
                Z z = ring[last_ - i].z;

                // test if already present in duplicant array
                if (!dupZHash.isNone(z)) {
                    bool already = false;
                    for (int d = dupFound-1; true; --d) {
                        if (dup[{d}].z == z) { already = true; break; }
                        if (dup[{d}].zHash.isNone(z)) { break; }
                        assert (d > 0);
                    }
                    if (already) { continue; }
                }

                // test for repetition (i and i+1 cannot be chess repetitions)
                for (int j = i + 2; j < ringCount_; ++j) {
                    if (ring[last_ - j].z == z) {
                        // append to duplicant array
                        dup[{dupFound}].z = z;
                        dup[{dupFound}].zHash = dupZHash;
                        dupZHash = ZHash{dupZHash, z};
                        ++dupFound;
                        break;
                    }
                    if (ring[last_ - j].zHash.isNone(z)) { break; }
                }

                if (!hisZHash.isNone(z)) {
                    bool already = false;
                    for (int h = hisFound-1; true; --h) {
                        if (his[{h}].z == z) { already = true; break; }
                        if (his[{h}].zHash.isNone(z)) { break; }
                        assert (h > 0);
                    }
                    if (already) { continue; }
                }

                // append to history array
                his[{hisFound}].z = z;
                his[{hisFound}].zHash = hisZHash;
                hisZHash = ZHash{hisZHash, z};
                ++hisFound;
            }
        }

        // rehash in opposite direction
        ZHash hisZHash;
        for (int h = hisFound-1; h >= 0; --h) {
            his[{h}].zHash = hisZHash;
            hisZHash = ZHash{hisZHash, his[{h}].z};
        }
        hisZHash_ = hisZHash;
        hisCount_ = hisFound;

        // rehash in opposite direction
        ZHash dupZHash;
        for (int d = dupFound-1; d >= 0; --d) {
            dup[{d}].zHash = dupZHash;
            dupZHash = ZHash{dupZHash, dup[{d}].z};
        }

        dupZHash_ = dupZHash;
        dupCount_ = dupFound;
    }

    // 2-fold repetition check
    bool has2(Z z) const {
        if (hisZHash_.isNone(z)) { return false; }

        // search for repetition in non-duplicate positions
        for (int h = 0; true; ++h) {
            if (his[{h}].z == z) { return true; }
            if (his[{h}].zHash.isNone(z)) { return false; }
            assert (h < hisCount_);
        }
    }

    // 3-fold repetition check
    bool has3(Z z) const {
        if (dupZHash_.isNone(z)) { return false; }

        // search for repetition in duplicate positions
        for (int d = 0; true; ++d) {
            if (dup[{d}].z == z) { return true; }
            if (dup[{d}].zHash.isNone(z)) { return false; }
            assert (d < dupCount_);
        }
    }
};

class Repetitions {
    array<RepSide, Color> v_;

public:
    void push(Color color, Z z) {
        return v_[color].push(z);
    }

    void normalize(Color) {
        for (auto& repSide : v_) {
            repSide.normalize();
        }
    }

    // 2-fold repetition check
    bool has2(Color color, Z z) const {
        return v_[color].has2(z);
    }

    // 3-fold repetition check
    bool has3(Color color, Z z) const {
        return v_[color].has3(z);
    }
};

#endif
