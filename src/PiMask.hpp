#ifndef PI_MASK_HPP
#define PI_MASK_HPP

#if defined __aarch64__

#include <arm_neon.h>
#define NEON_VECTOR

#endif

#include "simd128.hpp"
#include "Index.hpp"
#include "BitArray.hpp"

#ifndef NEON_VECTOR

constexpr int mask(u8x16_t v) {
    if (std::is_constant_evaluated()) {
        int result = 0;
        for (int i = 0; i < 16; ++i) {
            result |= (extract(v, i) >> 7) << i;
        }
        return result;
    /*
        // much faster, but somehow broke clang linker
        // https://stackoverflow.com/questions/74722950/convert-vector-compare-mask-into-bit-mask-in-aarch64-simd-or-arm-neon
        int hi = (::u64(v, 1) * U64(0x000103070f1f3f80)) >> 56;
        int lo = (::u64(v, 0) * U64(0x000103070f1f3f80)) >> 56;
        return (hi << 8) + lo;
    */
    } else {
        return __builtin_ia32_pmovmskb128(v);
    }
}

constexpr bool isFull(u8x16_t a) { return mask(a) == 0xffffu; }

class PieceSet : public BitSet<PieceSet, Pi> {
public:
    constexpr PieceSet () : BitSet{} {}
    constexpr explicit PieceSet (_t n) : BitSet{n} {}
    constexpr explicit PieceSet (u8x16_t v) : BitSet{static_cast<_t>(::mask(v))} {}
    constexpr explicit PieceSet (Pi pi) : BitSet{::singleton<_t>(+pi)} {}

    constexpr Pi piFirstVacant() const {
        for (Pi pi : range<Pi>()) {
            if (!has(pi)) {
                return pi;
            }
        }
        assert (false);
        return {PiKing};
    }
};

#else

// https://community.arm.com/arm-community-blogs/b/servers-and-cloud-computing-blog/posts/porting-x86-vector-bitmask-optimizations-to-arm-neon
constexpr u64_t mask4(u8x16_t v) {
    if (std::is_constant_evaluated()) {
        u64_t result = 0;
        for (int i = 0; i < 16; ++i) {
            result |= static_cast<u64_t>(::u8(v, i) >> 4) << (i << 2);
        }
        return result;
    } else {
        return vget_lane_u64(vreinterpret_u64_u8(vshrn_n_u16(vreinterpretq_u16_u8(v), 4)), 0);
    }
}

constexpr bool isFull(u8x16_t a) { return mask4(a) == ::full<_t>(); }

class PieceSet : public BitSet<PieceSet, Pi, u64_t> {
public:
    constexpr PieceSet () : BitSet{0} {}
    constexpr explicit PieceSet (_t n) : BitSet{n & U64(0x8888'8888'8888'8888)} {}
    constexpr explicit PieceSet (u8x16_t v) : PieceSet{static_cast<_t>(::mask4(v))} {}
    constexpr explicit PieceSet (Pi pi) : BitSet{::singleton<_t>((+pi << 2) + 3)} {}

    // get the first (lowest) bit set
    constexpr Pi first() const {
        return Pi{static_cast<Index::_t>(::lsb(v_) >> 2)};
    }

    // get the last (highest) bit set
    constexpr Pi last() const {
        return  Pi{static_cast<Index::_t>(::msb(v_) >> 2)};
    }

    constexpr Pi piFirstVacant() const {
        for (Pi pi : range<Pi>()) {
            if (!has(pi)) {
                return pi;
            }
        }
        assert (false);
        return {PiKing};
    }
};

#endif // NEON_VECTOR

class PieceSetBackward : public BitSet<PieceSetBackward, Pi> {
public:
    constexpr PieceSetBackward () : BitSet{} {}
    constexpr explicit PieceSetBackward (Pi pi) : BitSet{::singleton<_t>(+pi)} {}
    constexpr explicit PieceSetBackward (u8x16_t v) : BitSet{static_cast<_t>(::mask(v))} {}

    //support for range-based for-loop
    constexpr auto operator * () const { return last(); }
    constexpr auto& operator ++ () { *this -= PieceSetBackward{ last() }; return *this; }
};

class CACHE_ALIGN PiOneMask {
    using _t = u8x16_t;
    array<_t, Pi> v_;

public:
    consteval PiOneMask() {
        for (Pi pi : range<Pi>()) {
            std::array<uint8_t, 16> vec = {}; // zero
            vec[+pi] = 0xff;
            v_[pi] = std::bit_cast<u8x16_t>(vec);
        }
    }

    constexpr _t operator[] (Pi pi) const { return v_[pi]; }
};
extern const PiOneMask piOneMask;

template <>
struct BitArrayOps<u8x16_t> {
    using Arg = u8x16_t;
    static bool equals(Arg a, Arg b) { return ::isFull(a == b); }
};

// piece vector of boolean values: false (0) or true (0xff)
class PiMask : public BitArray<PiMask, u8x16_t> {
public:
    constexpr PiMask () : BitArray{} {}
    constexpr explicit PiMask (_t v) : BitArray{v} { assertOk(); }
    constexpr explicit PiMask (Pi pi) : BitArray{piOneMask[pi]} {}

    static constexpr PiMask any(_t v) { return PiMask{v != _t{}}; }

    constexpr _t v() const { return v_; } // _t v() const { return v_; }

    // check if either 0 or 0xff bytes are set
    constexpr bool isOk() const { return ::isFull(v_ == static_cast<_t>(v_ != _t{})); }

    // assert if either 0 or 0xff bytes are set
    constexpr void assertOk() const { assert (isOk()); }

    constexpr explicit operator PieceSet () const { assertOk(); return PieceSet{v_}; }
    constexpr explicit operator PieceSetBackward () const { assertOk(); return PieceSetBackward{v_}; }
    constexpr explicit operator bool () const { return bool{ PieceSet{*this} }; }

    constexpr auto mostValuable() const { return PieceSet{*this}; }
    constexpr auto leastValuable() const { return PieceSetBackward{*this}; }

    constexpr bool has(Pi pi) const { return PieceSet{v_}.has(pi); }
    constexpr bool has(PiMask mask) const { return PieceSet{*this}.has(PieceSet{mask}); }
    constexpr bool isSingleton() const { return PieceSet{*this}.isSingleton(); }
    constexpr int popcount() const { return PieceSet{*this}.popcount(); }

    // get the singleton piece index
    constexpr Pi pi() const { return PieceSet{*this}.index(); }

    constexpr auto begin() const { return PieceSet{*this}.begin(); }
    static constexpr auto end() { return PieceSet::end(); }

    friend ostream& operator << (ostream& os, PiMask mask) {
        auto flags{ os.flags() };
        os << std::hex << PieceSet{mask}.v();
        os.flags(flags);
        return os;
    }
};

class PiSquare {
    using _t = Square::_t;

    // defined to make debugging clear
    union {
        array<_t, Pi> square;
        u8x16_t u8x16;
    };

    static constexpr auto splat(Square sq) { return ::splat<u8x16_t>(+sq); }
    static constexpr auto none() { return ::splat<u8x16_t>(Square::none()); }

    constexpr bool has(Pi pi) const { return square[pi] != Square::none(); }
    constexpr PiMask at(Square sq) const { return PiMask{u8x16 == splat(*sq)}; }

public:
    constexpr PiSquare () { u8x16 = none(); }

    constexpr bool isOk(Pi _pi) const { return has(_pi) && pi(square[_pi]) == _pi; }

    #ifndef NDEBUG
        constexpr void assertOk(Pi pi) const { assert (isOk(pi)); }
    #else
        constexpr void assertOk(Pi) const {}
    #endif

    void set(Pi pi, Square sq) { assertOk(pi); assert (!has(sq)); square[pi] = *sq; }
    void drop(Pi pi, Square sq) { assert (!has(pi)); assert (!has(sq)); square[pi] = *sq; }
    void clear(Pi pi) { assertOk(pi); square[pi] = Square::none(); }

    void castle(Square kingTo, Pi piRook, Square rookTo) {
        assert (!piRook.is(PiKing));
        assert (sq(PiKing).isOn(Rank1));
        assert (sq(piRook).isOn(Rank1));
        assert (kingTo.is(G1) || kingTo.is(C1));
        assert (rookTo.is(F1) || rookTo.is(D1));

        assertOk(PiKing);
        assertOk(piRook);

        square[PiKing] = *kingTo;
        square[piRook] = *rookTo;

        assertOk(PiKing);
        assertOk(piRook);
    }

    constexpr bool has(Square sq) const { return bool{ at(sq) }; }
    constexpr Square sq(Pi pi) const { assertOk(pi); return square[pi]; }
    constexpr Pi pi(Square sq) const { assert (at(sq)); return at(sq).pi(); }

    constexpr PiMask any() const { return PiMask{u8x16 != none()}; }

    constexpr PiMask any(Rank rank) const {
        return PiMask{
            (u8x16 & ::splat<u8x16_t>( Square::none() ^ static_cast<_t>(File::mask()) ))
            == splat( Square{static_cast<File::_t>(0), rank} )
        };
    }
};

class PiType {
    enum piece_type_bit_enum : u8_t {
        None    = 0,
        Queens  = ::singleton<u8_t>(Queen),
        Rooks   = ::singleton<u8_t>(Rook),
        Bishops = ::singleton<u8_t>(Bishop),
        Knights = ::singleton<u8_t>(Knight),
        Pawns   = ::singleton<u8_t>(Pawn),
        Kings   = ::singleton<u8_t>(King),
        NB      = Knights | Bishops,
        BRQ     = Bishops | Rooks | Queens,
        PNK     = Pawns | Knights | Kings,
        PNB     = Pawns | NB,
        PNBR    = PNB | Rooks,
        NBRQ    = Knights | BRQ,
        PNBRQ   = Pawns | NBRQ,
        NBRQK   = NBRQ | Kings,
        All     = PNBRQ | Kings,
    };

    using _t = piece_type_bit_enum;

    // defined to make debugging clear
    union {
        array<piece_type_bit_enum, Pi> type;
        u8x16_t u8x16;
    };

    static constexpr auto splat(_t e) { return ::splat<u8x16_t>(e); }
    static constexpr auto none() { return splat(None); }

    constexpr _t element(Piece piece) const { return static_cast<_t>(::singleton<u8_t>(+piece)); }

    constexpr bool has(Pi pi, _t e) const { assertOk(pi); return (static_cast<u8_t>(type[pi]) & static_cast<u8_t>(e)) != 0; }
    constexpr bool is(Pi pi, Piece piece) const { assertOk(pi); return has(pi, element(piece)); }
    constexpr PiMask any(_t e) const { return PiMask::any(u8x16 & splat(e)); }

public:
    constexpr PiType () { u8x16 = none(); }

    constexpr bool isOk(Pi pi) const { return has(pi) && ::isSingleton(static_cast<u8_t>(type[pi])); }

    #ifndef NDEBUG
        constexpr void assertOk(Pi pi) const { assert (isOk(pi)); }
    #else
        constexpr void assertOk(Pi) const {}
    #endif

    void drop(Pi pi, Piece piece) { assert (!has(pi)); assert (!pi.is(PiKing) || piece.is(King)); type[pi] = element(*piece); }
    void clear(Pi pi) { assertOk(pi); assert (!pi.is(PiKing)); assert (!is(pi, King)); type[pi] = None; }

    constexpr bool has(Pi pi) const { return type[pi] != None; }
    constexpr bool isPawn(Pi pi) const { return is(pi, Pawn); }
    constexpr bool isRook(Pi pi) const { return is(pi, Rook); }
    constexpr bool isSlider(Pi pi) const { assertOk(pi); return has(pi, BRQ); } // B, R, Q
    constexpr Piece piece(Pi pi) const { assertOk(pi); return static_cast<Piece::_t>( ::lsb(static_cast<unsigned>(type[pi])) ); }

    constexpr PiMask any() const { return PiMask::any(u8x16); }
    constexpr PiMask any(NonKingPiece nonKing) const { return any(element(nonKing)); }

    constexpr PiMask sliders() const { return any(BRQ); } // B, R, Q
    constexpr PiMask leapers() const { return any(PNK); } // P, N, K
    constexpr PiMask officers() const { return any(NBRQ); } // N, B, R, Q
    constexpr PiMask nonKing() const { return any(PNBRQ); } // P, N, B, R, Q

    // less valuable pieces than given piece type
    constexpr PiMask lessValue(Piece piece) const {
        constexpr array<_t, Piece> LessValue = {
            PNBR,  // Queen
            PNB,   // Rook
            Pawns, // Bishop
            Pawns, // Knight
            None,  // Pawn
            PNBRQ, // King
        };
        return any(LessValue[piece]);
    }

    // less or equal value pieces than given piece type
    constexpr PiMask lessOrEqualValue(Piece piece) const {
        constexpr array<_t, Piece> LessOrEqualValue = {
            PNBRQ, // Queen
            PNBR,  // Rook
            PNB,   // Bishop
            PNB,   // Knight
            Pawns, // Pawn
            All,   // King
        };
        return any(LessOrEqualValue[piece]);
    }
};

class PiTrait {
    enum piece_trait_enum : u8_t {
        None        = 0,
        Checkers    = ::singleton<u8_t>(0), // any piece actually attacking enemy king
        Pinners     = ::singleton<u8_t>(1), // potential pinner: sliding piece that can attack the enemy king square on empty board
        Castlings   = ::singleton<u8_t>(2), // rook with castling rights
        EnPassants  = ::singleton<u8_t>(3), // pawn can be legally captured en passant OR pawn can perform a legal en passant capture
        Promotables = ::singleton<u8_t>(4), // any pawn on the 7th rank
        CheckersPinners = Checkers | Pinners, // Checkers + Pinners
    };

    using _t = piece_trait_enum;

    // defined to make debugging clear
    union {
        array<_t, Pi> trait;
        u8x16_t u8x16;
    };

    static constexpr auto splat(_t e) { return ::splat<u8x16_t>(e); }
    static constexpr auto none() { return splat(None); }

    constexpr PiMask any(_t e) const { return PiMask::any(u8x16 & splat(e)); }
    constexpr void clear(_t e) { u8x16 &= splat(static_cast<_t>(0xff ^ e)); }

    constexpr bool has(Pi pi, _t e) const {
        return (static_cast<u8_t>(trait[pi]) & static_cast<u8_t>(e)) != 0;
    }

    constexpr void add(Pi pi, _t e) {
        trait[pi] = static_cast<_t>(static_cast<u8_t>(trait[pi]) | static_cast<u8_t>(e));
    }

    constexpr void clear(Pi pi, _t e) {
        trait[pi] = static_cast<_t>(static_cast<u8_t>(trait[pi]) & (0xffu ^ static_cast<u8_t>(e)));
    }

public:
    constexpr PiTrait () { u8x16 = none(); }

    constexpr void clear(Pi pi) { trait[pi] = None; }
    constexpr bool has(Pi pi) const { return trait[pi] != None; }

    constexpr PiMask castlingRooks() const { return any(Castlings); }
    constexpr bool isCastling(Pi pi) const { return has(pi, Castlings); }
    constexpr void setCastling(Pi pi) { assert (!isCastling(pi)); add(pi, Castlings); }
    constexpr void clearCastlings() { clear(Castlings); }

    constexpr PiMask enPassantPawns() const { return any(EnPassants); }
    constexpr Pi piEnPassant() const { Pi pi = enPassantPawns().pi(); return pi; }
    constexpr bool isEnPassant(Pi pi) const { return has(pi, EnPassants); }
    constexpr void setEnPassant(Pi pi) { add(pi, EnPassants); }
    constexpr void clearEnPassants() { clear(EnPassants); }

    constexpr PiMask pinners() const { return any(Pinners); }
    constexpr bool isPinner(Pi pi) const { return has(pi, Pinners); }
    constexpr void clearPinners() { clear(Pinners); }
    constexpr void setPinner(Pi pi) { assert (!isPinner(pi)); add(pi, Pinners); }
    constexpr void clearPinner(Pi pi) { clear(pi, Pinners); }

    constexpr PiMask checkers() const { return any(Checkers); }
    constexpr void clearCheckers() { clear(Checkers); }
    constexpr void setChecker(Pi pi) { assert (!has(pi, Checkers)); add(pi, Checkers); }

    constexpr PiMask promotables() const { return any(Promotables); }
    constexpr bool isPromotable(Pi pi) const { return has(pi, Promotables); }
    constexpr void setPromotable(Pi pi) { add(pi, Promotables); }
};

class ShuffleToFront {
    using _t = u8x16_t;
    std::array<_t, 16> shuffle;
public:
    constexpr ShuffleToFront() : shuffle{{
        {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15},
        {1,0,2,3,4,5,6,7,8,9,10,11,12,13,14,15},
        {2,0,1,3,4,5,6,7,8,9,10,11,12,13,14,15},
        {3,0,1,2,4,5,6,7,8,9,10,11,12,13,14,15},
        {4,0,1,2,3,5,6,7,8,9,10,11,12,13,14,15},
        {5,0,1,2,3,4,6,7,8,9,10,11,12,13,14,15},
        {6,0,1,2,3,4,5,7,8,9,10,11,12,13,14,15},
        {7,0,1,2,3,4,5,6,8,9,10,11,12,13,14,15},
        {8,0,1,2,3,4,5,6,7,9,10,11,12,13,14,15},
        {9,0,1,2,3,4,5,6,7,8,10,11,12,13,14,15},
        {10,0,1,2,3,4,5,6,7,8,9,11,12,13,14,15},
        {11,0,1,2,3,4,5,6,7,8,9,10,12,13,14,15},
        {12,0,1,2,3,4,5,6,7,8,9,10,11,13,14,15},
        {13,0,1,2,3,4,5,6,7,8,9,10,11,12,14,15},
        {14,0,1,2,3,4,5,6,7,8,9,10,11,12,13,15},
        {15,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14},
    }} {}

    constexpr _t operator[] (Pi pi) const { return shuffle[+pi]; }
};

class PiOrder {
    using _t = u8x16_t;
    _t v_;

    static constexpr auto splat(Pi pi) { return ::splat<_t>(+pi); }

    static constexpr ShuffleToFront shuffleToFront{};
    static constexpr _t ordered = shuffleToFront[Pi{static_cast<Pi::_t>(0)}];

    constexpr bool isOk() const {
        // check all values [0, 15] are represented
        u32_t mask = 0;
        for (int i = 0; i < 16; ++i) {
            mask |= ::singleton<int>(::extract(v_, i));
        }
        return ::popcount(mask) == 16;
    }

    constexpr void assertOk() const { assert (isOk()); }

public:
    constexpr PiOrder () : v_{ordered} { assertOk(); }
    constexpr PiMask shuffle(PiMask pieces) const { return PiMask{ ::shuffle(pieces.v(), v_) }; }
    constexpr Pi operator[] (Pi pi) const { return static_cast<Pi::_t>( ::extract(v_, +pi) ); }

    constexpr PiOrder& forward(Pi pi) {
        PiMask mask{ v_ == splat(pi) }; // find index of pi in the shuffled vector
        v_ = ::shuffle(v_, std::bit_cast<_t>(shuffleToFront[mask.pi()])); // shuffle selected pi to the first position
        assertOk();
        return *this;
    }
};

class PiMaskIterator {
    PiOrder order_; // vector of piece indices
    PieceSet mask_; // shuffled PiMask bitset

public:
    constexpr PiMaskIterator (PiOrder order, PiMask pieces) : order_{order}, mask_{order.shuffle(pieces)} {}
    friend constexpr bool operator == (PiMaskIterator a, PieceSet b) { return a.mask_ == b; }

    constexpr auto operator * () const { return order_[*mask_]; }
    constexpr auto& operator ++ () { ++mask_; return *this; }
    constexpr auto begin() const { return *this; }
    constexpr auto end() const { return PieceSet{}; }
};

#endif
