#ifndef SCORE_HPP
#define SCORE_HPP

#include "Index.hpp"

// search tree distance in halfmoves
struct Ply : Index<Ply, 64, u8_t> {
    static constexpr Ply last() { return Ply{ size() - 1 }; } // Ply is clamped to [0 .. 63]
    /*static_assert(last() >= 2);*/

    constexpr explicit Ply(int n) : Index{static_cast<_t>(n)} {  assertOk(); }
    friend constexpr Ply operator""_ply(unsigned long long);

    constexpr Ply& operator += (Ply b) { v_ = std::min(v_ + b.v_, +last()); return *this; }
    constexpr Ply& operator -= (Ply b) { v_ = std::max(v_ - b.v_, 0); return *this; }

    friend constexpr Ply operator + (Ply a, Ply b) { return Ply{a} += b; }
    friend constexpr Ply operator - (Ply a, Ply b) { return Ply{a} -= b; }

    friend ostream& operator << (ostream& os, Ply ply) { return os << +ply.v_; }

    friend istream& operator >> (istream& is, Ply& ply) {
        int n{-1};
        auto before = is.tellg();
        is >> n;
        if (!is || !isOk(n)) { return io::fail_pos(is, before); }
        ply = Ply{n};
        return is;
    }
};
constexpr Ply operator""_ply(unsigned long long n) { return Ply{static_cast<Ply::_t>(n)}; }

// color to move of the given ply
constexpr Color::_t distance(Color c, Ply ply) { return static_cast<Color::_t>((+ply ^ +c) & Color::mask()); }

enum bound_enum {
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
    template <typename P, typename S> constexpr P pack(S shift) { return ::pack<P>(v_ & mask(), shift); }

    constexpr bool isNone() const { return v_ == NoBound; }
    constexpr bool isAny() const { return !isNone(); }
    constexpr bool is(Bound b) const { assert (isAny()); assert (b.isAny()); return v_ == b.v_; }
    constexpr bool has(Bound b) const { return v_ & b.v_; }
    constexpr auto weight() const { return ((v_ + 1) & 4) >> 1; } // v_ == ExactBound ? 2 : 0

    // flip FailLow and FailHigh
    constexpr Bound operator ~ () const { assert (isAny()); return static_cast<_t>(((v_ & 1) << 1) | ((v_ >> 1) & 1)); }

private:
    _t v_;
};
static_assert(Bound{FailHigh}.is(~Bound{FailLow}));
static_assert(Bound{FailLow}.is(~Bound{FailHigh}));
static_assert(Bound{ExactBound}.is(~Bound{ExactBound}));
static_assert(Bound{ExactBound}.weight() == 2);
static_assert(Bound{FailHigh}.weight() == 0);
static_assert(Bound{FailLow}.weight() == 0);
static_assert(Bound{NoBound}.weight() == 0);

static constexpr int ScoreBitWidth = 13;

// position evaluation score, fits in 13 bits
enum score_enum : i16_t {
    NoScore = -singleton(ScoreBitWidth-1), //-4096 TRICK: assume two's complement
    MinusInfinity = NoScore + 1, // no position should eval to it

    MateLoss = MinusInfinity + 1, // -4094, mated in 0, only even negative values for mated positions

    // ... negative mate range of scores (loss) ...

    MinEval = MateLoss + Ply::size(), // -4030, minimal (negative) non mate score

    // ... negative position static evaluation range of scores ...

    DrawScore = 0,

    //... positive position static evalutation range of scores ...

    MaxEval = -MinEval, // 4030, maximal (positive) non mate score bound for a position

    // ... positive mate range of scores (win) ...

    MateWin = -MateLoss, // 4094, mate in 0 (impossible), only odd positive values for positions winned with mate

    PlusInfinity = -MinusInfinity, // 4095, positive bound, no position should eval to it
};

// position evaluation score, fits in 13 bits
class Score {
public:
    using _t = score_enum;

private:
    using Arg = Score;
    _t v_;

    struct RawTag {};
    constexpr Score (_t e, RawTag) : v_{e} {}

public:
    static constexpr int bit_width() { return std::bit_width(static_cast<size_t>(-static_cast<int>(NoScore))); }
    static constexpr _t mask() { return ::mask<_t>(bit_width()); }

    constexpr Score () : v_{NoScore} {}
    constexpr explicit Score (_t e) : v_{e} { assertOk(); }

    template <typename T, typename S>
    static constexpr Score unpack(T packed, S shift) {
        int extracted = (packed >> shift) & mask();
        // sign extension
        constexpr auto sign_shift{ ::bit_width<int>() - bit_width() };
        return Score{static_cast<_t>((extracted << sign_shift) >> sign_shift), RawTag{}};
    }
    template <typename P, typename S> constexpr P pack(S shift) { return ::pack<P>(v_ & mask(), shift); }

    static constexpr Score mateLoss(Ply ply) { return Score{static_cast<_t>(MateLoss + +ply)}; } // MateLoss + ply
    static constexpr Score mateWin(Ply ply)  { return Score{static_cast<_t>(MateWin - +ply)}; } // MateWin - ply

    constexpr _t operator * () const { return v_; }
    constexpr bool isNone() const { return v_ == NoScore; }
    constexpr bool isAny() const { return MateLoss <= v_ && v_ <= MateWin; } // MateLoss <= v_ <= MateWin
    constexpr bool isEval() const { return MinEval <= v_ && v_ <= MaxEval; } // MinEval <= v_ <= MaxEval

    constexpr bool isOk() const { return isNone() || isAny(); }
    constexpr void assertOk() const { assert (isOk()); }

    constexpr Score operator - () const { assert (isAny()); return Score{static_cast<_t>(-v_)}; }
    friend constexpr bool operator == (Arg a, Arg b) { assert (a.isAny()); assert (b.isAny()); return a.v_ == b.v_; }
    friend constexpr auto operator <=> (Arg a, Arg b) { assert (a.isAny()); assert (b.isAny()); return a.v_ <=> b.v_; }
    constexpr bool isOk(Ply ply) const { return mateLoss(ply) <= *this && *this < mateWin(ply); }

    // 1_ply || 1_cp
    constexpr Score minus1() const {
        assert (isAny());
        //assert (v_ != MinEval); // boundary between mate and eval
        assert (v_ != MateLoss); // mate boundary
        return Score{static_cast<_t>(v_ - 1)};
    }

    constexpr Score tt(Ply ply) const {
        assert (isAny());

        auto v = v_;
        if (v < MinEval) {
            v = static_cast<_t>(v - +ply);
            assert (MateLoss <= v); assert (v < MateWin);
        }
        else if (MaxEval < v) {
            v = static_cast<_t>(v + +ply);
            assert (MateLoss <= v); assert (v < MateWin);
        }
        return Score{v};
    }

    constexpr Score fromTt(Ply ply) const {
        if (!isAny()) { return {}; }

        auto v = v_;
        if (v < MinEval) {
            v = static_cast<_t>(v + +ply);
            if (!(v < MinEval)) {
                // probably cache collision
                return {};
            }
        }
        else if (MaxEval < v) {
            v = static_cast<_t>(v - +ply);
            if (!(MaxEval < v)) {
                // probably cache collision
                return {};
            }
        }
        return Score{v};
    }

    friend ostream& operator << (ostream& os, Score score) {
        if (score.isNone()) { return os; }

        os << " score ";

        auto v = score.v_;
        if (v < MinEval) {
            assert ((v & 1) == 0); // even
            return os << "mate " << (MateLoss - v) / 2;
        }
        if (MaxEval < v) {
            assert ((v & 1) == 1); // odd
            return os << "mate " << (MateWin - v + 1) / 2;
        }

        return os << "cp " << static_cast<signed>(v);
    }
};

class Eval {
public:
    using _t = score_enum;

private:
    _t v_;

    struct RawTag {};
    constexpr Eval (_t e, RawTag) : v_{e} {}

public:
    static constexpr int bit_width() { return Score::bit_width(); }
    static constexpr _t mask() { return Score::mask(); }

    constexpr Eval () : v_{NoScore} {}
    constexpr explicit Eval (_t e) : v_{e} { assertOk(); }
    constexpr explicit Eval (Score s) : v_{*s} { assertOk(); }
    static constexpr Eval clamp(int e) { return Eval{static_cast<_t>(std::clamp<int>(e, MinEval, MaxEval))}; }
    friend constexpr Eval operator""_cp(unsigned long long);

    constexpr _t operator * () const { return v_; }
    constexpr explicit operator Score () const { assert (isAny()); return Score{v_}; }

    constexpr bool isNone() const { return v_ == NoScore; }
    constexpr bool isAny() const { return MinEval <= v_ && v_ <= MaxEval; }
    constexpr bool isOk() const { return isNone() || isAny(); }
    constexpr void assertOk() const { assert (isOk()); }

    template <typename T, typename S>
    static constexpr Eval unpack(T packed, S shift) {
        int extracted = (packed >> shift) & mask();
        constexpr auto sign_shift{ ::bit_width<int>() - bit_width() };
        return Eval{static_cast<_t>((extracted << sign_shift) >> sign_shift), RawTag{}};
    }
    template <typename P, typename S> constexpr P pack(S shift) const { return ::pack<P>(v_ & mask(), shift); }

    friend constexpr Eval operator + (Eval a, Eval b) { assert (a.isAny()); assert (b.isAny()); return clamp(a.v_ + b.v_); }
    friend constexpr Eval operator - (Eval a, Eval b) { assert (a.isAny()); assert (b.isAny()); return clamp(a.v_ - b.v_); }

    friend constexpr bool operator == (Eval a, Eval b) { assert (a.isAny()); assert (b.isAny()); return a.v_ == b.v_; }
    friend constexpr auto operator <=> (Eval a, Eval b) { assert (a.isAny()); assert (b.isAny()); return a.v_ <=> b.v_; }
};

constexpr Eval operator""_cp(unsigned long long n) { return Eval{static_cast<Eval::_t>(n)}; }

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
