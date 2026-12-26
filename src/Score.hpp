#ifndef SCORE_HPP
#define SCORE_HPP

#include "Index.hpp"

static constexpr int ScoreBitWidth = 13;

// position evaluation score, fits in 13 bits
enum score_enum : i16_t {
    NoScore = -singleton(ScoreBitWidth-1), // -4096 (two's complement min)
    MatedLoss, // -4095, worst reachable score, mated position (mated in 0 moves)

    MatedDeepest = MatedLoss + Ply::size() / 2 + 1, // -4062, mated in >= (Ply::size()/2 + 1) moves (TT grafting sentinel)
    MinEval, // -4061, minimal (negative) non-mate score

    DrawScore = 0,

    MaxEval = -MinEval, // +4061, maximal (positive) non-mate score
    MateDeepest, // +4062, mate in >= (Ply::size()/2 + 1) moves (TT grafting sentinel)

    MateIn1 = -MatedLoss - 1, // +4094, mate in 1 move, best reachable score
    PlusInfinity, // +4095, root open window beta bound, never returned as a score
};

static_assert (MinEval < DrawScore && DrawScore < MaxEval, "Ply::size() exceeds ScoreBitWidth capacity");

class Eval {
public:
    using _t = score_enum;
private:
    _t v_;
    struct RawTag {};
    constexpr Eval (RawTag, _t e) : v_{e} {}
public:
    static constexpr int bit_width() { return std::bit_width(static_cast<size_t>(-static_cast<int>(NoScore))); }
    static constexpr _t mask() { return ::mask<_t>(bit_width()); }

    constexpr Eval () : v_{NoScore} {}
    constexpr explicit Eval (_t e) : v_{e} { assertOk(); }
    static constexpr Eval clamp(int e) { return Eval{static_cast<_t>(std::clamp<int>(e, MinEval, MaxEval))}; }
    friend constexpr Eval operator""_cp(unsigned long long);
    constexpr Eval operator - () const { return Eval{static_cast<_t>(-v_)}; }

    constexpr _t operator * () const { return v_; }

    constexpr bool isNone() const { return v_ == NoScore; }
    constexpr bool isAny() const { return MinEval <= v_ && v_ <= MaxEval; }
    constexpr bool isOk() const { return isNone() || isAny(); }
    constexpr void assertOk() const { assert (isOk()); }

    template <typename T, typename S>
    static constexpr Eval unpack(T packed, S shift) {
        int extracted = (packed >> shift) & mask();
        constexpr auto sign_shift{ ::bit_width<int>() - bit_width() };
        return Eval{RawTag{}, static_cast<_t>((extracted << sign_shift) >> sign_shift)};
    }
    template <typename P, typename S> constexpr P pack(S shift) const { return ::pack<P>(v_ & mask(), shift); }

    friend constexpr Eval operator + (Eval a, Eval b) { assert (a.isAny()); assert (b.isAny()); return clamp(a.v_ + b.v_); }
    friend constexpr Eval operator - (Eval a, Eval b) { assert (a.isAny()); assert (b.isAny()); return clamp(a.v_ - b.v_); }

    friend constexpr bool operator == (Eval a, Eval b) { assert (a.isAny()); assert (b.isAny()); return a.v_ == b.v_; }
    friend constexpr auto operator <=> (Eval a, Eval b) { assert (a.isAny()); assert (b.isAny()); return a.v_ <=> b.v_; }
};
constexpr Eval operator""_cp(unsigned long long n) { return Eval{static_cast<Eval::_t>(n)}; }

// position evaluation score, fits in 13 bits
class Score {
public:
    using _t = score_enum;
private:
    using Arg = Score;
    _t v_;
    struct RawTag {};
    constexpr Score (RawTag, _t e) : v_{e} {}
public:
    static constexpr int bit_width() { return std::bit_width(static_cast<size_t>(-static_cast<int>(NoScore))); }
    static constexpr _t mask() { return ::mask<_t>(bit_width()); }

    constexpr Score () : v_{NoScore} {}
    constexpr Score (_t e) : v_{e} { assert (isOk()); }
    constexpr Score (Eval e) : v_{*e} {}

    template <typename T, typename S>
    static constexpr Score unpack(T packed, S shift) {
        int extracted = (packed >> shift) & mask();
        // sign extension
        constexpr auto sign_shift{ ::bit_width<int>() - bit_width() };
        return {RawTag{}, static_cast<_t>((extracted << sign_shift) >> sign_shift)};
    }
    template <typename P, typename S> constexpr P pack(S shift) const { return ::pack<P>(v_ & mask(), shift); }

    constexpr _t operator * () const { return v_; }
    constexpr explicit operator Eval () const { assert (isEval()); return Eval{v_}; }

    constexpr bool isOk() const { return NoScore <= v_ && v_ <= PlusInfinity; }
    constexpr bool isNone() const { return v_ == NoScore; }
    constexpr bool isAny() const { return MatedLoss <= v_ && v_ <= PlusInfinity; }
    constexpr bool isEval() const { assert (isAny()); return MinEval <= v_ && v_ <= MaxEval; } // Non-mate static/search evaluation: [MinEval .. MaxEval]
    constexpr bool isMate() const { assert (isAny()); return v_ <= MatedDeepest || MateDeepest <= v_; }

    friend constexpr bool operator == (Arg a, Arg b) { assert (a.isAny()); assert (b.isAny()); return a.v_ == b.v_; }
    friend constexpr auto operator <=> (Arg a, Arg b) { assert (a.isAny()); assert (b.isAny()); return a.v_ <=> b.v_; }

    // a-b score transition from child node to parent:
    // MatedIn(k) -> MateIn(k + 1) (saturated at MateDeepest), MateIn(k) -> MatedIn(k), eval -> -eval
    constexpr Score toParent() const {
        assert (isAny());
        return static_cast<_t>(-v_ - (v_ < MatedDeepest));
    }

    // a-b window transition from parent beta to child alpha (open window: alpha < score < beta)
    constexpr Score toAlpha() const {
        assert (isAny());
        return static_cast<_t>(-v_ - (MateDeepest < v_ && v_ < PlusInfinity));
    }

    // a-b window transition from parent alpha to child beta (open window: alpha < score < beta)
    constexpr Score toBeta() const {
        assert (isAny());
        return static_cast<_t>(-v_ - (MateDeepest < v_));
    }

    // zero-window lower bound: alpha = beta.minus1() (avoid 1_ply || 1_cp type mismatch)
    constexpr Score minus1() const {
        assert (isAny());
        assert (MatedLoss < v_); // cannot decrement below MatedLoss
        return static_cast<_t>(v_ - 1);
    }

    // a-b score transition from parent node to child:
    // MateIn(k) -> MatedIn(k - 1), MatedIn(k) -> MateIn(k), eval -> -eval
    constexpr Score toChild() const {
        assert (isAny());
        assert (MatedLoss < v_); // MatedIn(0) is terminal and has no children
        return static_cast<_t>(-v_ - (MateDeepest < v_));
    }

    // Shift ancestor score down along the PV by `ply` half-moves
    constexpr Score toChild(Ply ply) const {
        if (isNone()) { return {}; }
        assert (isAny());
        if (!isMate()) { return static_cast<_t>((+ply & 1) ? -v_ : v_); }

        Score score{*this};
        for (int i = 0; i < +ply; ++i) {
            score = score.toChild();
        }
        return score;
    }

    friend ostream& operator << (ostream& os, Score score) {
        assert (score.isOk());
        if (score.isNone()) { return os; }

        os << " score ";

        auto v = score.v_;
        if (v < MinEval) {
            return os << "mate " << MatedLoss - v; // v is negative: MatedLoss -> 0, MatedIn(k) -> -k
        }
        if (MaxEval < v) {
            if (v == PlusInfinity) { return os << "+inf"; }
            return os << "mate " << MateIn1 - v + 1; // v is positive: MateIn1 -> 1, MateIn(k) -> +k
        }

        return os << "cp " << static_cast<signed>(v);
    }
};

enum bound_enum : u8_t {
    NoBound = 0, // default invalid value
    FailLow = 0b01, // upper bound
    FailHigh = 0b10, // lower bound
    ExactBound = FailLow | FailHigh,
};

class Bound {
public:
    using _t = bound_enum;

    static constexpr int bit_width() { return 2; }
    static constexpr _t mask() { return static_cast<_t>((1u << bit_width()) - 1); }

    constexpr Bound () : v_{NoBound} {}
    constexpr Bound(_t b) : v_{b} {}

    template <typename T, typename S>
    static constexpr Bound unpack(T packed, S shift) { return static_cast<_t>(::unpack(packed, shift, mask())); }
    template <typename P, typename S> constexpr P pack(S shift) const { return ::pack<P>(v_ & mask(), shift); }

    constexpr bool isNone() const { return v_ == NoBound; }
    constexpr bool isAny() const { return !isNone(); }
    constexpr bool is(Bound b) const { assert (isAny()); assert (b.isAny()); return v_ == b.v_; }
    constexpr bool has(Bound b) const { assert (isAny()); assert (b.isAny()); return v_ & b.v_; }

    constexpr Bound operator ~ () const {
        assert (isAny());
        return is(FailLow) ? FailHigh : is(FailHigh) ? FailLow : *this;
    }
private:
    _t v_;
};

class PieceCountTable {
    union element_type {
        struct {
            u16_t centipawns; // material evaluation (pawn = 80)
            u8_t officers; // sum of Q = 12, R = 6, B/N = 4 (startpos total PieceMatMax = 40)
            array<u8_t, NonKingPiece> count; // number of pieces of the given type
        } s;
        u64_t n;
        static_assert (sizeof(s) == sizeof(n));
    };

    array<element_type, Piece> v_;

public:
    using _t = element_type;

    consteval PieceCountTable () {
        constexpr array<u16_t, Piece> centipawns = { 960, 480, 320, 320, 80, 0 }; // material eval: 12/6/4/4/1 * 80cp
        constexpr array<u8_t, Piece> officers = { 12, 6, 4, 4, 0, 0 }; // non pawn pieces values

        for (auto piece : range<Piece>()) {
            v_[piece].s.centipawns = centipawns[piece];
            v_[piece].s.officers = officers[piece];

            for (auto nonKing : range<NonKingPiece>()) {
                v_[piece].s.count[nonKing] = piece.is(nonKing);
            }
        }
    }

    constexpr _t operator[] (Piece piece) const { return v_[piece]; }
};
extern const PieceCountTable pieceCountTable;

class Material {
    using _t = PieceCountTable::_t;
    _t v_;

public:
    constexpr Material () { v_.n = 0; }

    void drop(Piece piece) { v_.n += ::pieceCountTable[piece].n; }
    void clear(NonKingPiece nonKing) { v_.n -= ::pieceCountTable[nonKing].n; }

    void promote(Officer officer) {
        clear(Pawn);
        drop(officer);
    }

    constexpr int count(NonKingPiece nonKing) const {
        return v_.s.count[nonKing];
    }

    // any queen, rook or pawn
    constexpr bool hasMatingPieces() const {
        return count(Pawn) || count(Rook) || count(Queen);
    }

    constexpr bool canNullMove() const {
        return v_.s.officers > 0;
    }

    // [0..6] startpos = 6, queens exchanged = 4, R vs R endgame = 1
    static constexpr int gamePhase(Material my, Material op) {
        auto phase = (my.v_.s.officers + op.v_.s.officers) / 12;
        return std::min(phase, 6);
    }
};

#endif
