#include <cctype>
#include <iomanip>
#include <optional>
#include <set>
#include <type_traits>
#include "common.hpp"
#include "perft.hpp"
#include "search.hpp"
#include "Position_impl.hpp"
#include "System.hpp"
#include "Tt.hpp"
#include "Uci.hpp"

namespace io {

ostream& app_version(ostream& os) {
    os << "petrel";

#ifdef VERSION
        os << ' ' << VERSION;
#endif

#ifdef GIT_DATE
    os << ' ' << GIT_DATE;
#else
    constexpr char year[] {__DATE__[7], __DATE__[8], __DATE__[9], __DATE__[10], '\0'};

    constexpr char month[] {
        (__DATE__[0] == 'O' && __DATE__[1] == 'c' && __DATE__[2] == 't') ? '1' :
        (__DATE__[0] == 'N' && __DATE__[1] == 'o' && __DATE__[2] == 'v') ? '1' :
        (__DATE__[0] == 'D' && __DATE__[1] == 'e' && __DATE__[2] == 'c') ? '1' : '0',

        (__DATE__[0] == 'J' && __DATE__[1] == 'a' && __DATE__[2] == 'n') ? '1' :
        (__DATE__[0] == 'F' && __DATE__[1] == 'e' && __DATE__[2] == 'b') ? '2' :
        (__DATE__[0] == 'M' && __DATE__[1] == 'a' && __DATE__[2] == 'r') ? '3' :
        (__DATE__[0] == 'A' && __DATE__[1] == 'p' && __DATE__[2] == 'r') ? '4' :
        (__DATE__[0] == 'M' && __DATE__[1] == 'a' && __DATE__[2] == 'y') ? '5' :
        (__DATE__[0] == 'J' && __DATE__[1] == 'u' && __DATE__[2] == 'n') ? '6' :
        (__DATE__[0] == 'J' && __DATE__[1] == 'u' && __DATE__[2] == 'l') ? '7' :
        (__DATE__[0] == 'A' && __DATE__[1] == 'u' && __DATE__[2] == 'g') ? '8' :
        (__DATE__[0] == 'S' && __DATE__[1] == 'e' && __DATE__[2] == 'p') ? '9' :
        (__DATE__[0] == 'O' && __DATE__[1] == 'c' && __DATE__[2] == 't') ? '0' :
        (__DATE__[0] == 'N' && __DATE__[1] == 'o' && __DATE__[2] == 'v') ? '1' :
        (__DATE__[0] == 'D' && __DATE__[1] == 'e' && __DATE__[2] == 'c') ? '2' : '0',

        '\0'
    };

    constexpr char day[] {((__DATE__[4] == ' ') ? '0' : __DATE__[4]), __DATE__[5], '\0'};

    os << ' ' << year << '-' << month << '-' << day;
#endif

#ifdef GIT_ORIGIN
        os << ' ' << GIT_ORIGIN;
#endif

#ifdef GIT_SHA
        os << ' ' << GIT_SHA;
#endif

#ifndef NDEBUG
        os << " DEBUG";
#endif

    return os;
}

constexpr istream& fail(istream& is) { is.setstate(std::ios::failbit); return is; }
constexpr istream& fail_char(istream& is) { is.unget(); return io::fail(is); }
static inline istream& fail_pos(istream& is, std::streampos here) { is.clear(); is.seekg(here); return io::fail(is); }
static inline istream& fail_rewind(istream& is) { return fail_pos(is, 0); }

using uchar_type = std::make_unsigned_t<char_type>;
constexpr bool isalpha(char_type c) { return std::isalpha(static_cast<uchar_type>(c)); }
constexpr bool isupper(char_type c) { return std::isupper(static_cast<uchar_type>(c)); }
constexpr bool isspace(char_type c) { return std::isspace(static_cast<uchar_type>(c)); }

constexpr char_type tolower(char_type c) { return static_cast<char_type>(std::tolower(static_cast<uchar_type>(c))); }
constexpr char_type toupper(char_type c) { return static_cast<char_type>(std::toupper(static_cast<uchar_type>(c))); }

constexpr bool is_token_end(istream& is) {
    auto peek = is.peek(); return peek == istream::traits_type::eof() || io::isspace(peek);
}

/// @brief Matches a case-insensitive token pattern in the input stream, ignoring whitespace.
/// @param in Input stream to read from.
/// @param token Token pattern to match (case-insensitive). May contain multi-word tokens
///              (e.g., "setoption name UCI_Chess960 value true").
/// @retval true Fully matches the token pattern, advancing the stream past the matched tokens.
/// @retval false Fails to match. Leaves the stream unchanged. Does not change the failbit.
bool consume(istream& is, czstring token) {
    if (token == nullptr) { token = ""; }

    auto state = is.rdstate();
    auto before = is.tellg();

    do {
        // skip leading whitespace
        while (io::isspace(*token)) { ++token; }
        is >> std::ws;

        // case insensitive match each character until end of token string (whitespace or \0)
        while (!io::isspace(*token)
            && io::tolower(*token) == io::tolower(is.peek())
        ) {
            ++token;
            is.ignore();
        }
    // continue matching the next word in the token (if present)
    } while (io::isspace(*token) && io::is_token_end(is));

    // ensure the token and the last stream word ended at the same time
    if (*token != '\0' || !io::is_token_end(is)) {
        // failure: restore stream state
        is.seekg(before);
        is.clear(state);
        return false;
    }

    // success: stream is advanced past the matched token
    return true;
}

consteval bool has_unique_chars(std::string_view sv) {
    for (size_t i = 0; i < sv.size(); ++i)
        if (sv.find(sv[i], i + 1) != std::string_view::npos)
            return false;
    return true;
}

template <typename Index>
concept CharIndex = IndexLike<Index> && requires {
    { Index::chars } -> std::convertible_to<std::string_view>;
    requires std::string_view{Index::chars}.size() == Index::size();
    requires has_unique_chars(Index::chars);
};

template <CharIndex Index>
constexpr std::optional<Index> from_char(char_type c) {
    auto pos = std::string_view{Index::chars}.find(c);
    if (pos == std::string_view::npos) { return std::nullopt; }
    return Index{ static_cast<typename Index::_t>(pos) };
}

template <CharIndex Index>
constexpr char_type to_char(Index index) {
    return std::string_view{Index::chars}[+index];
}

template <CharIndex Index>
constexpr char_type to_char(Index index, Color color) {
    auto c = to_char(index);
    return color.is(White) ? toupper(c) : c;
}

template <CharIndex Index>
constexpr std::optional<Index> read(istream& is) {
    char_type c{};
    if (!is.get(c)) { return std::nullopt; }
    auto parsed = from_char<Index>(c);
    if (!parsed) { fail_char(is); return std::nullopt; }
    return parsed;
}

template <CharIndex Index>
constexpr std::optional<std::pair<Index, Color>> read_colored(istream& is) {
    char_type c{};
    if (!is.get(c)) { return std::nullopt; }
    if (!isalpha(c)) { fail_char(is); return std::nullopt; }

    Color color{ isupper(c) ? White : Black };
    auto parsed = from_char<Index>(tolower(c));
    if (!parsed) { fail_char(is); return std::nullopt;}

    return std::pair{ *parsed, color };
}

template <typename Index> requires std::same_as<Index, Square>
std::optional<Square> read(istream& is) {
    auto before = is.tellg();
    auto file = read<File>(is);
    if (!file) { return std::nullopt; }
    auto rank = read<Rank>(is);
    if (!rank) { fail_pos(is, before); return std::nullopt; }
    return Square{*file, *rank};
}
} // namespace io

namespace { // anonymous namespace

istream& operator >> (istream& is, Ply& ply) {
    auto before = is.tellg();

    int n{};
    is >> n;
    if (!is || !Ply::isOk(n)) { return io::fail_pos(is, before); }

    ply = Ply{n};
    return is;
}

istream& operator >> (istream& is, Rule50& rule50) {
    auto before = is.tellg();

    int n{};
    is >> n;
    if (!is || !Rule50::isOk(n)) { return io::fail_pos(is, before); }

    rule50.v_ = n;
    return is;
}

istream& operator >> (istream& is, TimeInterval& timeInterval) {
    int msecs{};
    if (is >> msecs) {
        if (msecs < 0) { msecs = 0; }
        timeInterval = std::chrono::duration_cast<TimeInterval>(std::chrono::milliseconds{msecs} );
    }
    return is;
}

// trim trailing whitespace
void rtrim(std::string& str) {
    // Define the set of whitespace characters to remove (space, newline, carriage return, tab, etc.)
    const std::string whitespace = " \n\r\t\f\v";

    // Find the position of the last non-whitespace character
    size_t last_non_space = str.find_last_not_of(whitespace);

    // If a non-whitespace character is found, erase everything after it
    if (std::string::npos != last_non_space) {
        str.erase(last_non_space + 1);
    } else {
        // If the string contains only whitespace (or is empty), clear the string
        str.clear();
    }
}

/** Setup a chess position from a FEN string with chess legality validation */
class FenToBoard {
    struct SquareImportance {
        bool operator () (Square sq1, Square sq2) const {
            if (sq1.rank() != sq2.rank()) {
                return sq1.rank() < sq2.rank(); // Rank8 < Rank1
            }
            else {
                // FileD > FileE > FileC > FileF > FileB > FileG > FileA > FileH
                // order gains a few Elo
                constexpr array<int, File> order{7, 5, 3, 1, 0, 2, 4, 6};
                return order[sq1.file()] < order[sq2.file()];
            }
        }
    };
    using Squares = std::set<Square, SquareImportance>;

    array<Squares, Color, Piece> coloredPieces;
    array<int, Color> pieceCount = {{0, 0}};

    bool drop(Color, Piece, Square);

public:
    friend istream& read(istream&, FenToBoard&);
    bool dropPieces(Position& pos, Color colorToMove_);
};

istream& read(istream& is, FenToBoard& board) {
    is >> std::ws;
    int filePos = 0; int rankPos = 0;

    for (io::char_type c{}; is.get(c); ) {
        // end of board description field
        if (io::isspace(c)) {
            break;
        }

        if (io::isalpha(c)) {
            if (filePos > 7) {
                io::fail_char(is);
                io::error("invalid fen: file out of board");
                break;
            }

            if (rankPos > 7) {
                io::fail_char(is);
                io::error("invalid fen: rank out of board");
                break;
            }

            File file{static_cast<File::_t>( filePos^7 )};
            Rank rank{static_cast<Rank::_t>( rankPos )};

            Color color{io::isupper(c) ? White : Black};
            c = io::tolower(c);

            auto piece = io::from_char<Piece>(c);
            if (!piece) {
                io::fail_char(is);
                io::error("invalid fen: invalid char");
                break;
            }

            if (!board.drop(color, *piece, {file, rank})) {
                io::fail_char(is);
                break;
            }

            ++filePos;
            continue;
        }

        if ('1' <= c && c <= '8') {
            // convert digit symbol to offset and skip empty chessboard squares
            filePos += c - '0';
            if (filePos > 8) {
                io::fail_char(is);
                io::error("invalid fen: file out of board");
                break;
            }
            continue;
        }

        if (c == '/') {
            filePos = 0;
            ++rankPos;
            if (rankPos > 8) {
                io::fail_char(is);
                io::error("invalid fen: rank out of board");
                break;
            }
            continue;
        }

        // parsing error
        io::fail_char(is);
        io::error("invalid fen: invalid char");
        return is;
    }

    return is;
}

bool FenToBoard::drop(Color color, Piece piece, Square sq) {
    // the position representaion cannot hold more then 16 total pieces per color
    if (pieceCount[color] == Pi::size()) {
        io::error("invalid fen: too many total pieces");
        return false;
    }

    // max one king per each color
    if (piece.is(King) && !coloredPieces[color][King].empty()) {
        io::error("invalid fen: too many kings");
        return false;
    }

    // illegal pawn location
    if (piece.is(Pawn) && (sq.isOn(Rank1) || sq.isOn(Rank8))) {
        io::error("invalid fen: pawn on invalid rank");
        return false;
    }

    ++pieceCount[color];
    coloredPieces[color][piece].insert(color.is(White) ? sq : ~sq);
    return true;
}

bool FenToBoard::dropPieces(Position& position, Color colorToMove_) {
    // each side should have one king
    for (auto color : range<Color>()) {
        if (coloredPieces[color][King].empty()) {
            io::error("invalid fen: king is missing");
            return false;
        }
    }

    Position pos;

    for (auto color : range<Color>()) {
        Side side{colorToMove_.is(color) ? My : Op};

        for (auto piece : range<Piece>()) {
            while (!coloredPieces[color][piece].empty()) {
                auto coloredPiece = coloredPieces[color][piece].begin();

                if (!pos.dropValid(side, piece, *coloredPiece)) { return false; }

                coloredPieces[color][piece].erase(coloredPiece);
            }
        }
    }

    position = pos;
    return true;
}

template <io::CharIndex Index>
ostream& operator << (ostream& os, Index index) { return os << io::to_char(index); }

ostream& operator << (ostream& os, Square sq) { return os << sq.file() << sq.rank(); }

/*
ostream& operator << (ostream& os, Z z) {
    auto flags = os.flags();

    os << " [" << std::hex << std::setw(16) << std::setfill('0') << +z << "]";

    os.flags(flags);
    return os;
}
*/

/*
ostream& operator << (ostream& os, Bb bb) {
    os << "    a b c d e f g h\n";
    for (auto rank : range<Rank>()) {
        os << rank << " |";
        for (auto file : File::a_to_h()) {
            Square sq{file, rank};
            os << " " << (bb.has(sq) ? 'x'  : '.');
        }
        os << '\n';
    }
    os << "    a b c d e f g h\n";
    return os;
}
*/

ostream& operator << (ostream& os, TimeInterval timeInterval) {
    return os << std::chrono::duration_cast<std::chrono::milliseconds>(timeInterval).count();
}

template <typename nodes_type, typename duration_type>
constexpr nodes_type nps(nodes_type nodes, duration_type duration) {
    return (nodes * duration_type::period::den) / (static_cast<nodes_type>(duration.count()) * duration_type::period::num);
}

template <typename T> static T mebi(T bytes) { return bytes / (1024 * 1024); }
template <typename T> static constexpr T permil(T n, T m) { return (n * 1000) / m; }

template <typename T> concept Formattable = requires(const T& t, ostream& os) { t.format(os); };
template <Formattable F> ostream& operator << (ostream& os, const F& formattable) { formattable.format(os); return os; }

// apos ' after millions
struct Mega {
    u64_t v;
    ostream& format(ostream& os) const {
        if (v == 0) return os << '0';

        char buf[28];
        int idx = 27;
        buf[idx--] = '\0';

        int digitCount = 0;
        u64_t n = v;
        do {
            if (digitCount != 0 && digitCount % 6 == 0) {
                buf[idx--] = '\'';
            }
            buf[idx--] = '0' + (n % 10);
            n /= 10;
            ++digitCount;
        } while (n);

        return os << &buf[idx + 1];
    }
};

class BoardToFen {
    const PositionSide& whitePieces;
    const PositionSide& blackPieces;

public:
    BoardToFen (const PositionSide& w, const PositionSide& b) :
        whitePieces{w},
        blackPieces{b}
        {}

    friend ostream& operator << (ostream& os, const BoardToFen& board) {
        for (auto rank : range<Rank>()) {
            int emptySqCount = 0;

            for (auto file : File::a_to_h()) {
                Square sq{file, rank};

                if (board.whitePieces.has(sq)) {
                    if (emptySqCount != 0) { os << emptySqCount; emptySqCount = 0; }
                    os << io::to_char(board.whitePieces.pieceAt(sq), White);
                    continue;
                }

                if (board.blackPieces.has(~sq)) {
                    if (emptySqCount != 0) { os << emptySqCount; emptySqCount = 0; }
                    os << board.blackPieces.pieceAt(~sq);
                    continue;
                }

                ++emptySqCount;
            }

            if (emptySqCount != 0) { os << emptySqCount; }
            if (!rank.is(Rank1)) { os << '/'; }
        }

        return os;
    }
};

class CastlingToFen {
    std::set<io::char_type> castlingSet;

    void insert(const PositionSide& positionSide, Color color, ChessVariant chessVariant) {
        for (Pi pi : positionSide.castlingRooks()) {
            auto castlingSymbol = chessVariant.is(Chess960)
                ? io::to_char(positionSide.sq(pi).file(), color)
                : io::to_char(CastlingRules::castlingSide(positionSide.sqKing(), positionSide.sq(pi)), color);

            castlingSet.insert(castlingSymbol);
        }
    }

public:
    CastlingToFen (const PositionSide& whitePieces, const PositionSide& blackPieces, ChessVariant chessVariant) {
        insert(whitePieces, White, chessVariant);
        insert(blackPieces, Black, chessVariant);
    }

    friend ostream& operator << (ostream& os, const CastlingToFen& castling) {
        if (castling.castlingSet.empty()) { return os << '-'; }

        for (auto castlingSymbol : castling.castlingSet) {
            os << castlingSymbol;
        }
        return os;
    }
};

class EnPassantToFen {
    const PositionSide& op;
    Rank enPassantRank;

public:
    EnPassantToFen (const PositionSide& side, Color colorToMove_):
        op{side}, enPassantRank{colorToMove_.is(White) ? Rank6 : Rank3} {}

    friend ostream& operator << (ostream& os, const EnPassantToFen& enPassant) {
        if (!enPassant.op.enPassantPawns()) { return os << '-'; }

        return os << Square{enPassant.op.sqEnPassant().file(), enPassant.enPassantRank};
    }
};

ostream& fen(ostream& os, const Position& pos, Color colorToMove, ChessVariant chessVariant, int fullMoveNumber) {
    const auto& whitePieces = pos._(colorToMove.is(White) ? My : Op);
    const auto& blackPieces = pos._(colorToMove.is(Black) ? My : Op);

    return os << BoardToFen(whitePieces, blackPieces)
        << ' ' << colorToMove
        << ' ' << CastlingToFen{whitePieces, blackPieces, chessVariant}
        << ' ' << EnPassantToFen{pos._(Op), colorToMove}
        << ' ' << pos.rule50()
        << ' ' << fullMoveNumber;
}

// output move in UCI format
ostream& move(ostream& os, Move move, Color colorToMove, ChessVariant chessVariant) {
    bool isWhite{ colorToMove.is(White) };
    os << ' ';

    if (!move) {
        os << "0000";
        return os;
    }

    Square from{ move.from() };
    Square to{ move.to() };

    Square uciFrom{ isWhite ? from : ~from };
    Square uciTo{ isWhite ? to : ~to };

    if (!move.isSpecial()) {
        os << uciFrom << uciTo;
        return os;
    }

    // pawn promotion
    if (from.isOn(Rank7)) {
        // the type of a promoted pawn piece encoded in place of move to's rank
        uciTo = Square{ to.file(), isWhite ? Rank8 : Rank1 };
        os << uciFrom << uciTo << ::officerFrom(to.rank());
        return os;
    }

    // en passant capture
    if (from.isOn(Rank5) && to.isOn(Rank5)) {
        // en passant capture move internally encoded as pawn captures pawn
        os << uciFrom << Square{ to.file(), isWhite ? Rank6 : Rank3 };
        return os;
    }

    //TRICK: castling is "pawn" move as it needs special handling
    if (from.isOn(Rank1)) {
        // castling move internally encoded as the rook captures own king

        if (chessVariant.is(Orthodox)) {
            if (from.isOn(FileA)) { os << uciTo << Square{FileC, uciFrom.rank()}; return os; }
            if (from.isOn(FileH)) { os << uciTo << Square{FileG, uciFrom.rank()}; return os; }
        }

        // Chess960:
        os << uciTo << uciFrom;
        return os;
    }

    // all the rest pawn moves have MoveType::Special
    os << uciFrom << uciTo;
    return os;
}

// std::ostringstream output buffer
class OStream {
    static thread_local std::ostringstream buf;
    OStream (const OStream&) = delete;
    OStream& operator= (const OStream&) = delete;
public:
    OStream () = default;

    std::string_view take() {
        auto pos = buf.tellp();
        auto view = buf.view().substr(0, pos > 0 ? static_cast<size_t>(pos) : 0);
        buf.seekp(0);
        buf.clear();
        return view;
    }

    operator std::ostringstream& () const { return buf; }
    template <typename T> OStream& operator << (T&& val) { buf << std::forward<T>(val); return *this; }
};
thread_local std::ostringstream OStream::buf{ []{ std::string s; s.reserve(1024); return s; }() };

// RAII output stream, flushed to the_uci.output() on destruction
class Output : public OStream {
    bool flush_;
public:
    Output (bool flush = true) : flush_{flush} {}
    ~Output () { flush(flush_); }
    void flush(bool _flush = true) { the_uci.output(take(), _flush); }
};

} // anonymous namespace

istream& UciPosition::readBoard(istream& is) {
    FenToBoard board;
    if (!read(is, board)) { return is; };

    is >> std::ws;
    if (is.eof()) {
        // missing board data
        return io::fail_rewind(is);
    }

    auto before = is.tellg();
    auto parsed = io::read<Color>(is);
    if (!parsed) { return is; }
    auto colorToMove = *parsed;

    Position pos;
    if (!board.dropPieces(pos, colorToMove)) { return io::fail_pos(is, before); }
    if (!pos.afterDrop()) { return io::fail_pos(is, before); }

    static_cast<Position&>(*this) = pos;
    colorToMove_ = colorToMove;
    return is;
}

istream& UciPosition::readCastling(istream& is) {
    is >> std::ws;
    if (is.peek() == '-') { return is.ignore(); }

    while (is && !is.eof() && !io::isspace(is.peek())) {
        if (auto parsed = io::read_colored<CastlingSide>(is)) {
            auto [castlingSide, color] = *parsed;
            if (_(sideOf(color)).setValidCastling(castlingSide)) { continue; }
            return io::fail_char(is);
        }
        is.clear();

        if (auto parsed = io::read_colored<File>(is)) {
            auto [file, color] = *parsed;
            if (_(sideOf(color)).setValidCastling(file)) { continue; }
            return io::fail_char(is);
        }
        return is;
    }
    return is;
}

istream& UciPosition::readEnPassant(istream& is) {
    is >> std::ws;
    if (is.peek() == '-') { return is.ignore(); }
    auto before = is.tellg();

    if (auto parsed = io::read<Square>(is)) {
        auto ep = *parsed;
        if (!ep.isOn(colorToMove_.is(White) ? Rank6 : Rank3) || !setEnPassant(ep.file())) {
            return io::fail_pos(is, before);
        }
    }
    return is;
}

void UciPosition::readFen(istream& is) {
    readBoard(is);
    readCastling(is);
    readEnPassant(is);

    if (is && !is.eof()) {
        Rule50 rule50;
        is >> rule50;
        if (is) { setRule50(rule50); }

        is >> fullMoveNumber_;
        is.clear(); // ignore possibly missing 'halfmove clock' and 'fullmove number' fen fields
    }

    setZobrist();
    generateMoves();
    movesTotal_ = movesLeft();
}

std::optional<std::pair<Square, Square>> UciPosition::readMove(istream& is) const {
    auto before = is.tellg();

    auto parsed = io::read<Square>(is);
    if (!parsed) { io::fail_pos(is, before); return std::nullopt; }
    Square from{ colorToMove_.is(White) ? *parsed : ~*parsed };
    if (!_(My).has(from)) { io::fail_pos(is, before); return std::nullopt; }

    parsed = io::read<Square>(is);
    if (!parsed) { io::fail_pos(is, before); return std::nullopt; }
    Square to{ colorToMove_.is(White) ? *parsed : ~*parsed };

    // convert special moves (castling, promotion, ep) to the internal move format
    if (_(My).isPawn(from)) {
        if (from.isOn(Rank7)) {
            auto promoted = io::read<Officer>(is);
            if (!promoted || !io::is_token_end(is)) { io::fail_pos(is, before); return std::nullopt; }
            to = {to.file(), ::rankOf(*promoted)};
            return std::pair{from, to};
        }

        if (!io::is_token_end(is)) { io::fail_pos(is, before); return std::nullopt; }

        if (from.isOn(Rank5) && _(Op).enPassantPawns() && _(Op).sqEnPassant().file().is(to.file())) {
            to = {to.file(), Rank5};
        }

        return std::pair{from, to};
    }

    if (!io::is_token_end(is)) { io::fail_pos(is, before); return std::nullopt; }

    if (_(My).isKing(from)) {
        if (_(My).has(to)) { // Chess960 castling encoding
            if (!_(My).isCastling(to)) { io::fail_pos(is, before); return std::nullopt; }
            return std::pair{to, from};
        }
        if (from.is(E1) && to.is(G1)) {
            if (!_(My).has(H1) || !_(My).isCastling(H1)) { io::fail_pos(is, before); return std::nullopt; }
            return std::pair{H1, E1};
        }
        if (from.is(E1) && to.is(C1)) {
            if (!_(My).has(A1) || !_(My).isCastling(A1)) { io::fail_pos(is, before); return std::nullopt; }
            return std::pair{A1, E1};
        }
    }

    return std::pair{from, to};
}

void UciPosition::playMoves(istream& is, Repetitions& repetitions) {
    while (is >> std::ws && !is.eof()) {
        auto before = is.tellg();

        auto move = readMove(is);
        if (!move) { break; }
        auto [from, to] = *move;

        if (!isPossibleMove(from, to)) { io::fail_pos(is, before); break; }

        Position::makeMove(from, to);
        generateMoves();
        colorToMove_ = ~colorToMove_;

        if (rule50() == 0_ply) { repetitions = {}; }
        repetitions.push(colorToMove_, z());

        if (colorToMove_.is(White)) { ++fullMoveNumber_; }
    }
    movesTotal_ = movesLeft();
}

// fast exit: return the first legal move found
Move UciPosition::firstRootMove() const {
    for (Pi pi : _(My).any()) {
        if (!bbMovesOf(pi)) { continue; }
        return toMove(_(My).sq(pi), bbMovesOf(pi).first());
    }
    return {};
}

TimePoint SearchLimits::newSearch() {
    stop_.store(false, std::memory_order_release);
    nodes_ = 0;
    quotaCounter_ = 0;
    quotaLimit_ = QuotaLimit;
    lastMove_ = {};
    searchStartTime_ = timeNow();
    return searchStartTime_;
}

void SearchLimits::stop() {
    pondering_.store(false, std::memory_order_relaxed);
    stop_.store(true, std::memory_order_release);
}

void SearchLimits::ponderhit() {
    pondering_.store(false, std::memory_order_relaxed);
}

bool SearchLimits::setLimits(const UciLimits& go, const UciPosition& position) {
    static constexpr TimeInterval NoTime{};
    const Color my{ position.colorToMove() };

    maxDepth_ = go.depth;
    nodesLimit_ = go.nodes;
    pondering_.store(go.ponder, std::memory_order_relaxed);

    // minimum reasonable thinking time (search 100 nodes)
    auto setMinTime = [&]() { timePool_ = NoTime; timeStrategy_ = ExactTime; quotaLimit_ = QuotaLimitSmall; };

    if (go.nodes <= 0) { setMinTime(); return false; }

    if (go.movetime > NoTime) {
        timePool_ = go.movetime;
        timeStrategy_ = ExactTime;
        return true;
    }

    auto noTimeGiven = go.time[my] <= NoTime && go.inc[my] <= NoTime; // `go` without time limits
    if (go.infinite || noTimeGiven) {
        timePool_ = UnlimitedTime;
        timeStrategy_ = ExactTime;
        return true;
    }

    //TRICK: some GUI can send negative `time` when soft clock used, use `inc` for available time
    auto availableTime = go.time[my] <= NoTime ? go.time[my] + go.inc[my] : go.time[my];

    availableTime -= go.moveOverhead;
    if (availableTime <= NoTime) { io::error("availableTime <= 0ms"); setMinTime(); return true; }

    // [0..6] startpos = 6, queens exchanged = 4, R vs R endgame = 1
    int gamePhase = position.gamePhase();
    lowMaterialQuotaBonus_ = 4 - std::clamp(gamePhase, 1, 4);

    const auto lookAheadMoves = 0 < go.movestogo && go.movestogo < LookAheadMoves ? go.movestogo : LookAheadMoves;
    const auto lookAheadTime = [&](Color color) {
        return std::max(go.time[color], NoTime) + go.inc[color] * (lookAheadMoves-1);
    };

    // "maximum" time strategy: allocate 1/4 of all remaining time (including look ahead number of future time increments)
    auto maxTime = lookAheadTime(my) / 4; // 25%
    {
        if (lookAheadMoves < LookAheadMoves) {
            // solved for f(1) = 100%, f(2) = 75%, f(16) = 25%
            maxTime *= 19 + lookAheadMoves;
            maxTime /= 3 + 2 * lookAheadMoves;
        }

        // left board material correction
        maxTime *= 8 - std::clamp(gamePhase, 3, 5);
        maxTime /= 4; // 75%, 100%, 125%

        maxTime -= go.moveOverhead;
        if (maxTime <= NoTime) { io::error("maxTime <= 0ms"); setMinTime(); return true; }

        maxTime = std::min(maxTime, availableTime);
    }

    // average time per move
    const auto avgTime = [&](Color color) {
        //TRICK: avoid integer division operation if possible
        return lookAheadMoves < LookAheadMoves ? lookAheadTime(color)/lookAheadMoves : lookAheadTime(color)/LookAheadMoves;
    };

    // "optimum" time strategy: allocate time evenly between look ahead number of moves
    auto optTime = avgTime(my);
    {
        if (go.ponder) {
            auto ponderTime = std::min(avgTime(~my), avgTime(my)); // do not fully trust opponent time
            optTime += 5 * ponderTime / 8;
        }

        // allocate 1.6x more time for the first out of book move in the game (fill up TT and history data)
        if (go.isNewGame) { optTime *= 13; optTime /= 8; }

        // MaxQuota and/or HardMove time strategy may spend up to 5.12 times over average (optimium) move quota
        optTime *= 41 * MaxQuota * HardMove; // time * 512
        optTime /= 4096; //TRICK: OptimumTimeQuota * NormalMove = 100 ~= 4096/41

        optTime -= go.moveOverhead;
        if (optTime <= NoTime) { io::error("optTime <= 0ms"); setMinTime(); return true; }
    }

    timeStrategy_ = EasyMove;
    timePool_ = std::min(optTime, maxTime);
    assert (timePool_ > NoTime);

    if (timePool_ < QuotaSmallTime) { quotaLimit_ = QuotaLimitSmall; }
    return true;
}

Uci::Uci(ostream& os) :
    inputLine{std::string(1024, '\0')}, // preallocate 1024 bytes (~100 full moves)
    out_{os},
    bestmove_(sizeof("bestmove a7a8q ponder h2h1q"), '\0'),
    logStartTime{::timeNow()},
    pid_{System::getPid()}
{
    for (auto ply : range<Ply>()) { std::construct_at(&searchStack[ply], ply); }
    inputLine.clear();
    bestmove_.clear();
    ucinewgame();
}

void Uci::newGame() {
    the_tt.newGame();
    the_ttMeta.newGame();
    contMoves = {};
    inCheckKillers = {};
    go_.isNewGame = true;
}

void Uci::newSearch(bool isGo) {
    the_tt.newSearch(isGo);
    the_ttMeta.newSearch();

    std::string bestmove; // empty
    swapBestMove(bestmove); // cleanup
    if (!bestmove.empty()) { error("newsearch(), bestmove was not empty: ", bestmove); }

    lastInfoTime_ = lastNpsTime_ = limits.newSearch();
    lastInfoNodes_ = lastNpsNodes_ = 0;
    rootBestMoves = {};
}

void Uci::output(std::string_view message, bool flush) const {
    if (message.empty()) { return; }

    {
        std::scoped_lock lock{outMutex};
        out_ << message << '\n';
        if (flush) { out_.flush(); }

        if (debugOn_ && !logFileName.empty()) { _log('<', message, flush); }
    }
}

void Uci::_log(io::char_type tag, std::string_view message, bool flush) const {
    assert (!logFileName.empty() && logFile.is_open());

    if (!logFile && !logFileName.empty()) {
        // recover if the logFile is in a bad state
        logFile.clear();
        logFile.close();
        logFile.open(logFileName, std::ios::app);
        if (!logFile.is_open()) { return; }
    }

    auto timeStamp = ::elapsedSince(logStartTime);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(timeStamp).count();
    auto us = (std::chrono::duration_cast<std::chrono::microseconds>(timeStamp) % 1000).count();

    // format multi-line messages:

    size_t start = 0;
    while (start < message.size()) {
        auto end = message.find('\n', start);
        if (end == std::string_view::npos) { end = message.size(); }

        logFile << pid_
            << " " << ms << '.' << std::setfill('0') << std::setw(3) << us
            << " " << tag
            << message.substr(start, end - start)
            << '\n'
        ;
        start = end + 1; // skip '\n'
    }

    if (flush) { logFile.flush(); }
}

void Uci::log(io::char_type tag, std::string_view message) const {
    if (!logFileName.empty()) {
        std::scoped_lock lock{outMutex};
        _log(tag, message);
    }
}

void Uci::move(ostream& os, Move move, Ply ply) const {
    ::move(os, move, colorToMove(ply), chessVariant());
}

void Uci::fen(ostream& os, const Position& pos, Ply ply) const {
    ::fen(os, pos, colorToMove(ply), chessVariant(), fullMoveNumber(ply));
}

ostream& Uci::info_pv(ostream& os) const {
    os << pv.score();

    auto pvSize{ pv.size() };
    if (pvSize.isNone()) { return os; } // empty PV (no legal moves at root)

    os << " pv";
    {
        Color color{ colorToMove() };
        for (Ply ply; ply < pvSize; ++ply) {
            ::move(os, pv.move(ply), color, chessVariant());
            color = ~color;
        }
    }
    return os;
}

#ifndef NDEBUG
    void Node::assert_fail(std::string_view assertion, const char* file, unsigned int line, const char* func) const {
        OStream os; os << "Assertion failed (" << file << ": " << line << "): " << func << ": " << assertion;
        os << "\nroot fen " ; the_uci.fen(os, the_uci.searchStack[{}]);
        os << " moves";
        for (Ply p; p <= this->ply; ++p) { the_uci.move(os, the_uci.searchStack[p].currentMove, p); }

        os << "\nnode " << the_uci.limits.getNodes() << " fen "; the_uci.fen(os, *this, this->ply);
        os << "\nply " << ply
            << ", depth " << depth
            << "," << score
            << ", alpha" << alpha
            << ", beta" << beta
            << ")"
        ;

        os << "\ndepth " << the_uci.pv.depth(); the_uci.info_pv(os) << '\n';

        io::error(std::string{ os.take() });
        std::exit(EXIT_FAILURE); // graceful exit without core dump
    }

    void assert_fail(std::string_view assertion, const char* file, unsigned int line, const char* func) {
        OStream os; os << "Assertion failed (" << file << ": " << line << "): " << func << ": " << assertion;
        io::error(std::string{ os.take() });
        std::exit(EXIT_FAILURE); // graceful exit without core dump
    }
#endif

void io::error(std::string_view prefix, std::string_view suffix) { the_uci.error(prefix, suffix); }

void Uci::error(std::string_view prefix, std::string_view suffix) const {
    OStream os;
    os << appName_ << " " << pid_ << " " << prefix << suffix << '\n';

    // search debugging info
    if (limits.getNodes() > 0) {
#ifndef NDEBUG
    if (!debugPosition.empty()) { os << debugPosition << '\n'; }
    if (!debugGo.empty()) { os << debugGo << '\n'; }
#endif
    }

    auto error_message{ os.take() };
    io::cerr << error_message << std::flush;
    log('!', error_message);
}

void Uci::info(std::string_view message) const {
    if (message.empty()) { return; }
    log('*', message);
}

void Uci::processInput(istream& is) {
    std::string currentLine(1024, '\0'); // preallocate 1024 bytes (~100 full moves)
    while (std::getline(is, currentLine)) {
        if (debugOn_) { log('>', currentLine); }

        inputLine.clear(); //clear previous errors
        inputLine.str(currentLine);
        inputLine >> std::ws;

        if      (consume("go"))        { go(); }
        else if (consume("position"))  { position(); }
        else if (consume("stop"))      { stop(); }
        else if (consume("ponderhit")) { ponderhit(); }
        else if (consume("isready"))   { isready(); }
        else if (consume("setoption")) { setoption(); }
        else if (consume("set"))       { setoption(); }
        else if (consume("ucinewgame")){ ucinewgame(); }
        else if (consume("uci"))       { uciok(); }
        else if (consume("debug"))     { setDebugOn(); }
        else if (consume("perft"))     { perft(); }
        else if (consume("bench"))     { bench(); }
        else if (consume("wait"))      { wait(); }
        else if (consume("quit"))      { break; }
        else if (consume("exit"))      { break; }

        if (leftUnparsedInput()) {
            inputLine.clear();
            auto errorPos{static_cast<size_t>(std::max<std::streamoff>(0, inputLine.tellg()))};
            error("unparsed input->", currentLine.substr(errorPos));
        }
    }
}

void Uci::uciok() const {
    Output ob;
    ob << "id name " << io::app_version;
    ob << "\nid author Aleks Peshkov";
    ob << "\noption name Hash type spin min " << ::mebi(the_tt.minSize())
        << " max " << ::mebi(the_tt.maxSize())
        << " default " << ::mebi(the_tt.size());
    ob << "\noption name Move Overhead type spin min " << UciLimits::MoveOverheadDefault << " max 10000 default " << go_.moveOverhead;
    ob << "\noption name Ponder type check default " << (go_.canPonder ? "true" : "false");
    ob << "\noption name UCI_Chess960 type check default " << (chessVariant().is(Chess960) ? "true" : "false");
    ob << "\noption name Debug type check default " << (debugOn_ ? "true" : "false");
    ob << "\noption name Debug Log File type string default " << (logFileName.empty() ? "<empty>" : logFileName);
    ob << "\nuciok";
}

void Uci::setoption() {
    consume("name");

    if (consume("Hash")) {
        consume("value");
        setHash();
        return;
    }

    if (consume("Move Overhead")) {
        consume("value");

        TimeInterval moveOverhead{};
        inputLine >> moveOverhead;
        go_.moveOverhead = std::max(moveOverhead, UciLimits::MoveOverheadDefault);

        if (!inputLine) { io::fail_rewind(inputLine); }
        return;
    }

    if (consume("Ponder")) {
        consume("value");

        if (consume("true"))  { go_.canPonder = true; return; }
        if (consume("false")) { go_.canPonder = false; return; }

        io::fail_rewind(inputLine);
        return;
    }

    if (consume("UCI_Chess960")) {
        consume("value");

        if (consume("true"))  { chessVariant_ = Chess960; return; }
        if (consume("false")) { chessVariant_ = Orthodox; return; }

        io::fail_rewind(inputLine);
        return;
    }

    if (consume("Debug Log File")) {
        consume("value");

        inputLine >> std::ws;
        std::string newFileName;
        std::getline(inputLine, newFileName);
        ::rtrim(newFileName);

        if (newFileName.empty() || newFileName == "<empty>") {
            if (logFile.is_open()) {
                info("Debug Log File set <empty>");
                logFile.close();
            }
            logFileName.clear();
            return;
        }

        if (newFileName != logFileName) {
            if (logFile.is_open()) {
                info("Debug Log File set \"" + newFileName + "\"");
                logFile.close();
                logFileName.clear();
            }

            logFile.open(newFileName, std::ios::app);
            if (!logFile.is_open()) {
                error("failed opening Debug Log File: ", newFileName);
                return;
            }
            logFileName = std::move(newFileName);
            logStartTime = ::timeNow();
        }

        return;
    }

    //TRICK: test for "Debug Log File" should be the earlier
    if (consume("Debug")) {
        consume("value");

        if (consume("true"))  { debugOn_ = true; return; }
        if (consume("false")) { debugOn_ = false; return; }

        io::fail_rewind(inputLine);
        return;
    }
}

void Uci::setDebugOn() {
    if (!leftUnparsedInput()) {
        Output ob;
        ob << "info string debug is " << (debugOn_ ? "on" : "off");
        return;
    }

    if (consume("on"))  { debugOn_ = true; info("debug on"); return; }
    if (consume("off")) { debugOn_ = false; info("debug off"); return; }

    io::fail_rewind(inputLine);
}

void Uci::setHash() {
    size_t quantity = 0;
    inputLine >> quantity;
    if (!inputLine) {
        io::fail_rewind(inputLine);
        return;
    }

    io::char_type unit{'m'}; // default is megabytes
    inputLine >> unit;
    inputLine.clear();

    switch (io::tolower(unit)) {
        case 't':
            quantity *= 1024;
            /* fallthrough */
        case 'g':
            quantity *= 1024;
            /* fallthrough */
        case 'm':
            quantity *= 1024;
            /* fallthrough */
        case 'k':
            quantity *= 1024;
            /* fallthrough */
        case 'b':
            break;

        default: {
            io::fail_rewind(inputLine);
            return;
        }
    }

    the_tt.setSize(quantity);
    newGame();
}

void Uci::ucinewgame() {
    newGame();
    readStartPos();
    setPositionMoves();
}

void Uci::readStartPos() {
    static std::istringstream startpos{"rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"};
    position_.readFen(startpos);

    // rewind for next use:
    startpos.clear();
    startpos.seekg(0);
}

void Uci::position() {
    if (!leftUnparsedInput()) {
        Output ob;
        ob << "info" << Score{ position_.evaluate() };
        ob << " fen "; fen(ob, position_);
        return;
    }

    wait();

#ifndef NDEBUG
    debugPosition = inputLine.str();
#endif

    if (consume("fen")) {
        position_.readFen(inputLine);
    } else if (consume("startpos")) {
        readStartPos();
    }

    setPositionMoves();
}

void Uci::setPositionMoves() {
    repetitions = {};
    repetitions.push(colorToMove(), position_.z());

    if (consume("moves")) {
        position_.playMoves(inputLine, repetitions);
    }

    repetitions.normalize(colorToMove());

    do {
        auto z = position_.z();
        auto [ttEntry, p, ttHit] = TtEntry::probe(the_tt.addr<TtEntry>(z), z);
        if (!ttHit) { break; }

        auto ttMove = ttEntry.ttMove(z);
        if (!ttMove) { break; }
        if (!position_.isPossibleMove(ttMove.from(), ttMove.to())) { break; }

        pv.newSearch(position_.toMove(ttMove), ttEntry.bound().is(ExactBound) ? ttEntry.score() : Score{});
        return;
    } while (false);

    // TT miss
    pv.newSearch(position_.firstRootMove()); // some legal move in worst case
}

void Uci::savePv() {
    // clone position
    PositionMoves pos{position_};

    Ply   depth = pv.depth();
    Score score = pv.score();
    auto pvSize = pv.size();

    for (Ply ply; ply < pvSize; ++ply) {
        auto move = pv.move(ply);
        assert (pos.isPseudoLegal(move));

        pos.generateMoves();
        assert (pos.isPossibleMove(move));
        auto staticEval = pos.inCheck() ? Eval{} : pos.evaluate();

        auto p_ttEntry = the_tt.addr<TtEntry>(pos.z());
        TtEntry{ pos.z(), score, ExactBound, depth, move.ttMove(), staticEval }.write(p_ttEntry);

        pos.makeMove(move.from(), move.to());
        score = score.toChild();
        depth -= 1_ply;
    }
}

void Uci::go() {
    newSearch();

    do {
        #ifndef NDEBUG
            debugGo = inputLine.str();
        #endif

        if (position_.movesTotal() == 0) { break; } // nothing to search

        go_.readGo(inputLine);
        if (leftUnparsedInput()) { break; } // parsing error
        infinite_ = go_.infinite;

        if (position_.movesTotal() == 1) {
            // immediate move, not an error case, optimization
            //TODO: add ponder move
            info_bestmove();
            return;
        } else if (limits.setLimits(go_, position_)) {
            auto started = mainSearchThread.start([this] {
                searchStack[{}].searchRoot(position_);
                info_bestmove();
            });
            if (!started) { break; }

            go_.isNewGame = false;
            std::this_thread::yield();
            return;
        }
    } while (false);

    // error: search not started, report some bestmove without any search
    {
        Output ob;
        ob << "bestmove"; move(ob, pv.move());
    }

    std::string bestmove; // empty
    swapBestMove(bestmove); // cleanup

    if (bestmove.empty()) {
        error("search not started");
    } else {
        error("search not started, bestmove was not empty: ", bestmove);
    }
}

void UciLimits::readGo(istream& is) {
    time = {}; // `wtime`/`btime`
    inc = {}; // `winc`/`binc`
    movetime = {};
    nodes = NodeLimitNone;
    movestogo = 0;
    depth = Ply::last();
    ponder = false;
    infinite = false;

    while (is >> std::ws, !is.eof()) {
        if      (io::consume(is, "wtime"))    { is >> time[White]; }
        else if (io::consume(is, "btime"))    { is >> time[Black]; }
        else if (io::consume(is, "winc"))     { is >> inc[White]; }
        else if (io::consume(is, "binc"))     { is >> inc[Black]; }
        else if (io::consume(is, "movetime")) { is >> movetime; }
        else if (io::consume(is, "nodes"))    { is >> nodes; }
        else if (io::consume(is, "movestogo")){ is >> movestogo; if (movestogo < 0) { movestogo = 0; } }
        else if (io::consume(is, "depth"))    { int d; is >> d;  if (Ply::isOk(d)) { depth = Ply{d}; } }
        else if (io::consume(is, "ponder"))   { ponder = true; }
        else if (io::consume(is, "infinite")) { infinite = true; }
        else { break; }
    }
}

void Uci::outputBestMove() {
    std::string bestmove; // empty
    swapBestMove(bestmove); // cleanup
    output(bestmove); // usually empty and does nothing
}

void Uci::swapBestMove(std::string& bestmove) {
    std::scoped_lock lock{bestmoveMutex};
    bestmove_.swap(bestmove);
}

void Uci::stop() {
    infinite_ = false;
    outputBestMove();
    limits.stop();
    std::this_thread::yield();
}

void Uci::ponderhit() {
    outputBestMove();
    limits.ponderhit();
    std::this_thread::yield();
}

void Uci::wait() {
    mainSearchThread.waitNotBusy();
}

template <bool Instant>
ostream& Uci::info_nps(ostream& os) const {
    auto nodes = limits.getNodes();
    auto time = ::timeNow();

    os << " nodes " << nodes;

    auto elapsedTime = time - limits.searchStartTime();
    if (elapsedTime >= 1ms) {
        os << " time " << elapsedTime;

        // for average nps
        auto deltaNodes = nodes;
        auto deltaTime = elapsedTime;

        if constexpr (Instant) {
            if (nodes - lastInfoNodes_ >= 1000 && time - lastInfoTime_ >= 1ms) {
                // common case
                lastNpsNodes_ = lastInfoNodes_;
                lastNpsTime_ = lastInfoTime_;
            }

            // smooth nps by using larger interval
            deltaNodes = nodes - lastNpsNodes_;
            deltaTime = time - lastNpsTime_;
        }

        if (deltaNodes > 0) {
            os << " nps " << ::nps(deltaNodes, deltaTime);
        }
    }

    lastInfoNodes_ = nodes;
    lastInfoTime_ = time;
    return os;
}

void Uci::info_pv() const {
#ifndef NDEBUG
    bool flush = true;
#else
    bool flush = limits.getNodes() >= 1'000'000;
#endif

    Output ob{flush};
    ob << "info depth " << pv.depth(); info_nps<true>(ob); info_pv(ob);
}

void Uci::info_bestmove() {
    the_tt.endSearch(the_ttMeta.writes > 0);

    Output ob;
    auto delayed = limits.pondering() || infinite_;

    if (limits.getNodes() > 0) {
        ob << "info depth " << pv.depth(); info_nps(ob); info_pv(ob);
        if (delayed) { ob.flush(); } else { ob << '\n'; }
    }

    ob << "bestmove"; move(ob, pv.move());
    if (go_.canPonder && pv.size() > 1_ply) {
        ob << " ponder"; move(ob, pv.move(1_ply), 1_ply);
    }

    if (delayed) {
        std::string bestmove{ ob.take() };
        swapBestMove(bestmove); // save bestmove for later output
        if (!bestmove.empty()) { error("old bestmove ignored: ", bestmove); }
    }
}

void Uci::isready() const {
    Output ob;
    ob << "readyok";
    if (hasNewNodes()) {
        ob << "\ninfo depth " << pv.depth(); info_nps<true>(ob); info_pv(ob);
    }
}

void Uci::perft() {
    newSearch(false);

    Ply depth{1};
    inputLine >> depth;
    depth = std::clamp(depth, 1_ply, 18_ply); // current Tt implementation limit

    mainSearchThread.start([this, depth] {
        NodePerft{position_, depth}.visitRoot();
        info_perft_bestmove();
    } );
}

void Uci::info_perft_bestmove() const {
    the_tt.endSearch(the_ttMeta.writes > 0);

    Output ob;
    if (hasNewNodes()) { ob << "info"; info_nps(ob) << '\n'; }
    ob << "bestmove 0000";
}

void Uci::info_perft_depth(Ply depth, node_count_t perft) const {
    Output ob;
    ob << "info depth " << depth; info_nps(ob) << " perft " << perft;
}

void Uci::info_perft_currmove(int moveCount, Move currentMove, node_count_t perft) const {
    Output ob;
    ob << "info currmovenumber " << moveCount;
    info_nps<true>(ob);
    ob << " currmove"; move(ob, currentMove);
    ob << " perft " << perft;
}

void Uci::bench() {
    std::string goLimits;

    inputLine >> std::ws;
    std::getline(inputLine, goLimits);

    bench(goLimits);
}

void Uci::bench(std::string_view goLimits) {
    if (goLimits.empty()) {
#ifndef NDEBUG
        goLimits = "depth 9 nodes 100000"; // default for slow debug build
#else
        goLimits = "depth 18 nodes 50000000"; // default
#endif
    }

    std::istringstream goStream{std::string{goLimits}};
    go_.readGo(goStream);

    static constexpr std::string_view positions[][2] = {
        //{"2r2rk1/ppR5/1n1n4/3PNP2/3q3p/5Qp1/P5PP/1B3R1K w - - 0 28", "bm c7g7; id mate#11 talkchess.com/forum/viewtopic.php?p=937997"},
        {"1B1Q2K1/q1p4P/4P3/3Pk1p1/1r1NrR1b/4pn1P/1pRp2n1/1B2N2b w - -", "bm c2c7; id mate#2 talkchess.com/viewtopic.php?p=190985"},
        //{"3R1R2/K3k3/1p1nPb2/pN2P2N/nP1ppp2/4P3/6P1/4Qq1r w - -", "bm e1e2; id mate#5 talkchess.com/viewtopic.php?p=904264"}, // depth 13
        {"8/1Pp5/nP5K/p7/8/8/PR6/2r4k w - -", "bm b7b8n id Dann Corbit aleks.underpromotion.09"},
        {"1k2b3/4bpp1/p2pp1P1/1p3P2/2q1P3/4B3/PPPQN2r/1K1R4 w - -", "bm f5f6 id Dann Corbit aleks.pawn-race.01"},
        {"2b3r1/6pp/1kn2p2/7N/ppp1PN2/5P2/1PP2KPP/R7 b - - 1 28", "bm b6a5 talkchess.com/forum/viewtopic.php?t=85672"},
        {"2kr3r/Qbp1q1bp/1np3p1/5p2/2P1pP2/1PN3P1/PBK3BP/3RR3 w - - 0 21", "bm e1e4; id petrel 20251206"},
        {"2r3k1/p1rqbppp/1pn1p3/1b1pP3/3P1N1P/5NPB/PP3P2/R1RQ2K1 w - - 0 20 moves f3e1 c6b4 c1c7 c8c7 h3g4 b5a4 b2b3 a4b5 a2a3 b4c6 e1g2 c6a5", "bm f4e6; id petrel 20251231"},
        {"rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", "id startpos"},
    };

    uciok();

    node_count_t ttWrites{0};
    node_count_t ttReads{0};
    node_count_t ttHits{0};

    node_count_t benchNodes{0};
    TimeInterval benchTime{};

    for (auto pos : positions) {
        auto fen{pos[0]};
        inputLine.clear();
        inputLine.str({fen.data(), fen.size()});

        position_.readFen(inputLine);
        setPositionMoves();

        if (leftUnparsedInput()) {
            error("failed parsing bench position fen ", fen);
            continue;
        }

        {
            Output ob;
            ob << "\n# " << pos[1];
            ob << "\nposition fen " << fen;
            ob << "\ngo " << goLimits;
        }

        newGame();
        newSearch();
        if (limits.setLimits(go_, position_)) {
            auto searchStart = lastInfoTime_;
            searchStack[{}].searchRoot(position_);

            benchTime += ::elapsedSince(searchStart);
            benchNodes += limits.getNodes();

            ttWrites += the_ttMeta.writes;
            ttReads += the_ttMeta.reads;
            ttHits += the_ttMeta.hits;
        }

        info_bestmove();
    }

    if (benchTime > TimeInterval{}) {
        auto benchMicroseconds{ static_cast<unsigned long>(std::chrono::duration_cast<std::chrono::microseconds>(benchTime).count()) };

        Output ob;
        ob << '\n'
            << Mega{ttWrites} << " tt-writes, " << Mega{ttReads} << " tt-reads, "  << Mega{ttHits} << " tt-hits\n"
            << Mega{benchNodes} << " nodes " << Mega{(benchMicroseconds)} << " usec " << Mega{::nps(benchNodes, benchTime)} << " nps";
    }
}
