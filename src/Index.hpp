#ifndef INDEX_HPP
#define INDEX_HPP

#include <algorithm>
#include <ranges>
#include "bitops.hpp"

using MovesNumber = u8_t; // number of (legal) moves in the position

// continue or stop search
enum class ReturnStatus {
    Continue, // continue search normally
    Stop,     // stop current search (timeout or other termination reason)
    Cutoff,   // prune current node search (futility or beta cutoff)
};
#define RETURN_IF_STOP(visitor) { if (visitor == ReturnStatus::Stop) { return ReturnStatus::Stop; } } ((void)0)
#define RETURN_CUTOFF(visitor) { ReturnStatus status = visitor; if (status != ReturnStatus::Continue) { return status; }} ((void)0)

template <typename T>
concept enum_or_integral = std::is_enum_v<T> || std::is_integral_v<T>;

template <typename Index>
concept IndexLike = requires {
    { Index::size() } -> std::integral;
    requires Index::size() >= 1;

    typename Index::_t;
    requires enum_or_integral<typename Index::_t>;
    requires std::is_constructible_v<Index, typename Index::_t>;

    requires requires (Index i) { { +i } -> std::convertible_to<int>; };
};

template <IndexLike Index> constexpr auto range() {
    return std::views::iota(0, Index::size()) | std::views::transform(
        [](int i) { return Index{static_cast<Index::_t>(i)}; }
    );
}

template <int Size> constexpr auto range() { return std::views::iota(0, Size); }

// Multidimensional array template
template <typename V, IndexLike Index, IndexLike... Indices>
class array : public std::array<array<V, Indices...>, Index::size()> {
    using Base = std::array<array<V, Indices...>, Index::size()>;

    // delete all integral overloads
    template <typename N> requires std::integral<N> auto& operator[](N) = delete;
    template <typename N> requires std::integral<N> const auto& operator[](N) const = delete;

public:
    constexpr auto& operator[](Index i) { return Base::data()[+i]; }
    constexpr const auto& operator[](Index i) const { return Base::data()[+i]; }
};

// Partial specialization for single dimension
template <typename V, IndexLike Index>
class array<V, Index> : public std::array<V, Index::size()> {
    using Base = std::array<V, Index::size()>;

    // delete all integral overloads
    template <typename N> requires std::integral<N> auto& operator[](N) = delete;
    template <typename N> requires std::integral<N> const auto& operator[](N) const = delete;

public:
    constexpr auto& operator[](Index i) { return Base::data()[+i]; }
    constexpr const auto& operator[](Index i) const { return Base::data()[+i]; }
};

// Typesafe implementation using "curiously recurring template pattern"
template <class self_type, size_t Size, typename value_type = int>
class Index {
    using Self = self_type;
    using Arg = Self;

public:
    using _t = value_type; // _t v_

protected:
    _t v_; // _t v_

public:
    static constexpr int size() { static_assert (Size >= 1); return Size; }
    static constexpr int bit_width() { return std::bit_width(size() - 1u); }
    static constexpr _t mask() { return static_cast<_t>(::mask<unsigned>(bit_width())); }

    static constexpr bool isOk(int n) { return 0 <= n && n < size(); }
    constexpr bool isOk() const { return isOk(v_); }
    constexpr void assertOk() const { assert (isOk()); }

    constexpr explicit Index (_t i) : v_{i} {} // can be invalid default value

    constexpr int operator + () const { assertOk(); return +v_; } // static_cast<int>
    constexpr _t  operator * () const requires std::is_enum_v<_t> { assertOk(); return v_; } // static_cast<_t>(v_)

    constexpr bool is(_t i) const { return v_ == i; }
    constexpr bool is(Self i) const { return is(*i); }

    template <typename S> constexpr int pack(S shift) { return ::pack(v_, shift); }
    template <typename P, typename S> constexpr P pack(S shift) { return ::pack<P>(v_, shift); }

    template <typename P, typename S> static constexpr Self unpack(P packed, S shift) {
        return Self{::unpack(packed, shift, mask())};
    }

    constexpr Self& operator ++ () { assertOk(); v_ = static_cast<_t>(v_+1); return static_cast<Self&>(*this); }
    [[nodiscard]] constexpr Self operator ++ (int) { Self before{v_}; ++(*this); return before; }

    constexpr Self operator ~ () const { assertOk(); return Self{static_cast<_t>(v_ ^ mask())}; }

    friend constexpr bool operator == (Arg a, Arg b) { return +a == +b; }
    friend constexpr auto operator <=> (Arg a, Arg b) { return +a <=> +b; }
};

// search tree distance in halfmoves
struct Ply : Index<Ply, 64, u8_t> {
    static constexpr Ply last() { return Ply{ size() - 1 }; } // Ply is clamped to [0 .. 63]
    /*static_assert(last() >= 2);*/

    constexpr Ply() : Index{0} {}
    constexpr explicit Ply(int n) : Index{static_cast<_t>(n)} {  assertOk(); }
    friend constexpr Ply operator""_ply(unsigned long long);

    constexpr _t operator * () const { return v_; } // static_cast<_t>(v_)
    constexpr bool isNone() const { return v_ == 0; }
    constexpr bool hasAny() const { return !isNone(); }

    constexpr Ply& operator += (Ply b) { v_ = std::min(+v_ + +b.v_, +last()); return *this; }
    constexpr Ply& operator -= (Ply b) { v_ = std::max(+v_ - +b.v_, 0); return *this; }

    friend constexpr Ply operator + (Ply a, Ply b) { return Ply{a} += b; }
    friend constexpr Ply operator - (Ply a, Ply b) { return Ply{a} -= b; }

    friend ostream& operator << (ostream& os, Ply ply);
};
constexpr Ply operator""_ply(unsigned long long n) { return Ply{static_cast<Ply::_t>(n)}; }

// number of halfmoves without capture or pawn move
class Rule50 {
public:
    using _t = u8_t;
    _t v_;
    static constexpr int Draw = 100;
    static constexpr bool isOk(int n) { return 0 <= n && n <= Draw; }

    constexpr Rule50() : v_{0} {}
    constexpr void next() { v_ = v_ < Draw ? v_ + 1 : Draw; }
    constexpr bool isDraw() const { return v_ == Draw; }

    friend constexpr bool operator == (Rule50 rule50, Ply ply) { return rule50.v_ == +ply; }
    friend constexpr auto operator <=> (Rule50 rule50, Ply ply) { return rule50.v_ <=> +ply; }

    friend ostream& operator << (ostream& os, Rule50 rule50);
};

enum side_to_move_enum {
    My, // side to move
    Op, // not side to move
};
constexpr side_to_move_enum operator ~ (side_to_move_enum side) { return static_cast<side_to_move_enum>(side ^ 1); }
struct Side : Index<Side, 2, side_to_move_enum> { constexpr Side (_t v) : Index{v} {} };

enum chess_variant_enum { Orthodox, Chess960 };
struct ChessVariant : Index<ChessVariant, 2, chess_variant_enum> { constexpr ChessVariant(_t v) : Index{v} {} };

enum piece_index_enum : u8_t { PiKing = 0 }; // king index is always 0
struct Pi : Index<Pi, 16, piece_index_enum> { constexpr Pi (_t pi) : Index{pi} {} };
struct PieceList : Index<PieceList, 2*Pi::size()> { constexpr PieceList(_t v) : Index{v} {} };

enum file_enum { FileA, FileB, FileC, FileD, FileE, FileF, FileG, FileH, };
struct File : Index<File, 8, file_enum> {
    static constexpr std::string_view chars = "abcdefgh";
    constexpr File (_t file) : Index{file} {}
};

enum rank_enum { Rank8, Rank7, Rank6, Rank5, Rank4, Rank3, Rank2, Rank1, };
struct Rank : Index<Rank, 8, rank_enum> {
    static constexpr std::string_view chars = "87654321";
    constexpr Rank (_t rank) : Index{rank} {}
    constexpr Rank forward() const { return static_cast<_t>(v_ + Rank2 - Rank1); }
};

enum direction_enum { FileDir, RankDir, DiagonalDir, AntidiagDir };
struct Direction : Index<Direction, 4, direction_enum> {
    constexpr Direction (_t dir) : Index{dir} {}
};

enum square_enum : u8_t {
    A8, B8, C8, D8, E8, F8, G8, H8,
    A7, B7, C7, D7, E7, F7, G7, H7,
    A6, B6, C6, D6, E6, F6, G6, H6,
    A5, B5, C5, D5, E5, F5, G5, H5,
    A4, B4, C4, D4, E4, F4, G4, H4,
    A3, B3, C3, D3, E3, F3, G3, H3,
    A2, B2, C2, D2, E2, F2, G2, H2,
    A1, B1, C1, D1, E1, F1, G1, H1,
};

class Bb;
class Square : public Index<Square, 64, square_enum> {
    enum { FileShift = 0, RankShift = FileShift + File::bit_width() };

public:
    static constexpr _t none() { return static_cast<_t>(0xff); } // no square

    constexpr Square () : Index{none()} {}
    constexpr Square (_t sq) : Index{sq} {}
    constexpr Square (File file, Rank rank) : Square{static_cast<_t>(file.pack(FileShift) | rank.pack(RankShift))} {}

    constexpr File file() const { return File::unpack(v_, FileShift); }
    constexpr Rank rank() const { return Rank::unpack(v_, RankShift); }

    constexpr Square operator^ (Square mask) const { return static_cast<_t>(v_ ^ +mask); }

    // flip side of the board (vertical mirror)
    constexpr Square operator ~ () const { return *this ^ static_cast<_t>(070); }

    // king dependant horizontal mirror mask
    constexpr Square mirrorMask() const { return static_cast<_t>(file() < FileE ? 7 : 0); }

    // king move crossed the horizontal middle line
    static constexpr bool isMidCrossed(Square from, Square to) { return +(from ^ to) & 4; }

    /// move pawn forward
    constexpr Square forward() const { return static_cast<_t>(v_ + A8 - A7); }

    constexpr bool isOn(Rank r) const { return rank() == r; }
    constexpr bool isOn(File f) const { return file() == f; }

// defined in Bb.hpp

    constexpr Bb bb(signed fileOffset, signed rankOffset) const; // BitBoard of the square + offset (or empty if not on board)
    constexpr Bb bbRank() const; // BitBoard of the rank of the square (excluding the square itself)
    constexpr Bb bbFile() const; // BitBoard of the file of the square (excluding the square itself)
    constexpr Bb bbDiagonal() const; // BitBoard of the diagonal of the square (excluding the square itself)
    constexpr Bb bbAntidiag() const; // BitBoard of the antidiagonal of the square (excluding the square itself)
    constexpr Bb bb(Direction) const; // BitBoard of the direction of the square (excluding the square itself)

    friend ostream& operator << (ostream& os, Square sq);
};

enum color_enum { White, Black };
struct Color : Index<Color, 2, color_enum> {
    static constexpr std::string_view chars = "wb";
    constexpr Color (_t v) : Index{v} {}
    constexpr Color operator ~ () const { return static_cast<_t>(v_ ^ Color::mask()); }
    constexpr Color ply(Ply ply) const { return static_cast<_t>(v_ ^ (+ply & Color::mask())); } // color from ply distance
};

enum castling_side_enum { KingSide, QueenSide };
struct CastlingSide : Index<CastlingSide, 2, castling_side_enum> {
    static constexpr std::string_view chars = "kq";
    constexpr CastlingSide(_t v) : Index{v} {}
};

enum piece_type_enum {
    Queen = 0,
    Rook = 1,
    Bishop = 2,
    Knight = 3,
    Pawn = 4,
    King = 5,
};

// Queen, Rook, Bishop
struct Slider : Index<Slider, 3, piece_type_enum> {
    constexpr Slider (_t slider) : Index{slider} {}
};

// Queen, Rook, Bishop, Knight
struct Officer : Index<Officer, 4, piece_type_enum> {
    static constexpr std::string_view chars = "qrbn";
    constexpr Officer (_t officer) : Index{officer} {}
};

 // Queen, Rook, Bishop, Knight, Pawn
struct NonKingPiece : Index<NonKingPiece, 5, piece_type_enum> {
    constexpr NonKingPiece (_t nonKing) : Index{nonKing} {}
};

// Queen, Rook, Bishop, Knight, Pawn, King
struct Piece : Index<Piece, 6, piece_type_enum> {
    static constexpr std::string_view chars = "qrbnpk";
    constexpr Piece (_t piece_type) : Index{piece_type} {}
    constexpr Piece (Slider slider) : Index{*slider} {}
    constexpr Piece (Officer officer) : Index{*officer} {}
    constexpr Piece (NonKingPiece nonKing) : Index{*nonKing} {}
};

constexpr bool isSlider(piece_type_enum piece_type) { return piece_type < Knight; } // Queen, Rook, Bishop
constexpr bool isLeaper(piece_type_enum piece_type) { return piece_type >= Knight; } // Knight, Pawn, King

// encoding of the promoted piece type inside "to" square
constexpr Rank rankOf(Officer officer) { return static_cast<Rank::_t>(*officer); }

// decoding promoted piece type from move destination square rank
constexpr Officer officerFrom(Rank rank) { return Officer{static_cast<Officer::_t>(*rank)}; }

enum move_type_enum { MoveSpecial, MoveRB, MoveQN, MoveKing };
struct MoveType : Index<MoveType, 4, move_type_enum> { explicit constexpr MoveType(_t v) : Index{v} {} };

enum class CanBeKiller { No, Yes }; // No = 0, Yes = 1

// 13 bits
struct TtMove {
public:
    using _t = u16_t;

private:
    enum { ShiftTo = 0, ShiftFrom = ShiftTo + Square::bit_width(), ShiftKiller = ShiftFrom + Square::bit_width()};

#ifndef NDEBUG
    union {
        _t v_;
        struct PACKED {
            Square::_t to_ : Square::bit_width();
            Square::_t from_ : Square::bit_width();
            CanBeKiller canBeKiller_ : 1;
        } u;
    };
#else
    _t v_;
#endif

    struct RawTag {};
    constexpr TtMove (int n, RawTag) : v_{static_cast<_t>(n & mask())} {}

public:
    static constexpr int bit_width() { return 13; }
    static constexpr _t mask() { return ::mask<_t>(bit_width()); }

    constexpr TtMove () : v_{0} {} // no move (null move)
    constexpr explicit TtMove (int n) : v_{static_cast<_t>(n & mask())} { assertOk(); }

    constexpr TtMove (Square from, Square to, CanBeKiller canBeKiller)
        : v_ {static_cast<_t>(to.pack(ShiftTo) | from.pack(ShiftFrom) | ::pack(canBeKiller, ShiftKiller))}
    { assertOk(); }

    template <typename P, typename S>
    constexpr P pack(S shift) const { return ::pack<P>(v_ & mask(), shift); }

    template <typename T, typename S>
    static constexpr TtMove unpack(T packed, S shift) { return TtMove{ ::unpack(packed, shift, mask()), RawTag{} }; }

    constexpr int operator + () const { return +v_; }

    constexpr bool isOk() const { return v_ == 0 || +from() != 0 || +to() != 0; } // check for canonical null move
    constexpr void assertOk() const { assert (isOk()); }

    constexpr Square from() const { return Square::unpack(v_, ShiftFrom); }
    constexpr Square to() const { return Square::unpack(v_, ShiftTo); }
    constexpr CanBeKiller canBeKiller() const { return ::unpack(v_, ShiftKiller, CanBeKiller::Yes); }

    friend constexpr bool operator == (TtMove a, TtMove b) { return a.v_ == b.v_; }
    constexpr explicit operator bool() const { return v_ != 0; }
};

static_assert (sizeof(TtMove) == sizeof(u16_t));

// Move { Square to:6; Square from:6; CanBeKiller:1; MoveType:2; } (15 bits)
// Any move's squares coordinates are relative to its side. Black side's move should flip squares before printing.
// moveType == Special for castling moves and for any pawn move
// Castling encoded as the castling rook moves over own king source square.
// Pawn promotion piece type encoded in place of destination square rank.
// En passant capture encoded as the pawn moves over captured pawn square.
// Null move is encoded as 0 {A8A8}
class Move {
    enum { ShiftTo = 0, ShiftFrom = ShiftTo + Square::bit_width(), ShiftKiller = ShiftFrom + Square::bit_width(), ShiftType = ShiftKiller + 1};
    using _t = u16_t;

#ifndef NDEBUG
    union {
        _t v_;
        struct PACKED {
            Square::_t to_ : Square::bit_width();
            Square::_t from_ : Square::bit_width();
            CanBeKiller canBeKiller_ : 1;
            move_type_enum moveType_ : MoveType::bit_width();
        } u;
    };
#else
    _t v_;
#endif

public:
    static constexpr int bit_width() { return 15; }
    constexpr Move() : v_{0} {} // no move (null move)
    constexpr Move (TtMove ttMove, MoveType moveType)
        : v_{static_cast<_t>(+ttMove | moveType.pack(ShiftType))}
    { assertOk(); }

    constexpr TtMove ttMove() const { return TtMove{v_}; }

    constexpr void assertOk() const { assert (v_ == 0 || +from() != 0 || +to() != 0); } // check for canonical null move

    constexpr Square from() const { assert (*this); return Square::unpack(v_, ShiftFrom); }
    constexpr Square to() const { assert (*this); return Square::unpack(v_, ShiftTo); }
    constexpr CanBeKiller canBeKiller() const { assert (*this); return ::unpack(v_, ShiftKiller, CanBeKiller::Yes); }
    constexpr MoveType moveType() const { assert (*this); return MoveType::unpack(v_, ShiftType); }
    constexpr bool isSpecial() const { return moveType().is(MoveSpecial); }

    friend constexpr bool operator == (Move a, Move b) { return a.v_ == b.v_; }
    constexpr explicit operator bool() const { return v_ != 0; }
};

static_assert (sizeof(Move) == sizeof(u16_t));

class Z {
public:
    using _t = u64_t;

    enum zobrist_index_enum { Castling = 6, EnPassant = 7 };
    struct Index : ::Index<Index, 8> {
        using Base = ::Index<Index, 8>;
        constexpr Index (zobrist_index_enum zi) : Base{zi} {}
        constexpr Index (Piece::_t piece_type) : Base{piece_type} {}
        constexpr Index (Piece piece) : Index{*piece} {}
        constexpr Index (NonKingPiece nonKing) : Index{*nonKing} {}
        constexpr Index (Officer officer) : Index{*officer} {}
    };

private:
    _t v_;

    // numbers generated by tests/zobrist.cpp script
    enum : _t {
        ZQueen  = U64(0x021e'ad9a'5df9'38a3),
        ZRook   = U64(0x021e'c945'b9d3'57e3),
        ZBishop = U64(0x022a'593c'dfb4'31d7),
        ZKnight = U64(0x0270'cd5b'd8a4'7e5d),
        ZPawn   = U64(0x0314'727e'e966'd5e1),
        ZKing   = U64(0x031f'ab2e'768a'4de1),
        ZCastling = ZRook ^ ZPawn, // rook with castling right encoded as pawn on rank1
        ZEnPassant = ::rotateleft(ZPawn, A4), // A4 => A8, en passant pawn encoded as pawn on rank8
    };

    static constexpr _t zIndex[] = {
        ZQueen, ZRook, ZBishop, ZKnight, ZPawn, ZKing, ZCastling, ZEnPassant
    };

protected:
    // only for testing
    constexpr explicit Z(_t n) : v_{n} {}

public:
    constexpr Z () : v_{0} {}
    constexpr Z(Index zi, Square sq) : v_{::rotateleft(zIndex[+zi], +sq)} {}

    constexpr _t operator + () const { return v_; }
    constexpr Z operator ~ () const { return Z{::byteswap(v_)}; }
    friend constexpr Z operator ^ (Z a, Z b) { return Z{a.v_ ^ b.v_}; }
    friend constexpr _t operator & (Z a, _t b) { return a.v_ & b; }

    [[nodiscard]] friend constexpr bool operator == (Z a, Z b) { return a.v_ == b.v_; }
};

static_assert (Z{Z::EnPassant, A4} == Z{Pawn, A8});
static_assert (Z{Z::EnPassant, B4} == Z{Pawn, B8});

// https://www.talkchess.com/forum/viewtopic.php?p=554664#p554664
class ZHash {
    using _t = u64_t;
    _t v_;
    static constexpr _t hash(Z z) { return ::singleton<_t>(z & 077); }

public:
    constexpr ZHash () : v_{0} {}
    constexpr ZHash (ZHash zHash, Z z) : v_{zHash.v_ | hash(z)} {}
    constexpr bool has(Z z) const { return v_ & hash(z); }
};

#endif
