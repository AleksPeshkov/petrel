#include "Bb.hpp"
#include "Hyperbola.hpp"
#include "PiMask.hpp"
#include "Score.hpp"
#include "Tt.hpp"
#include "Uci.hpp"

/* for more globals see also nnue.cpp */

constexpr const InBetween inBetween; // 32k 64*64*8, used by constexpr CastlingRules
constinit const HyperbolaDir hyperbolaDir; // 4k 64*4*16
constinit const HyperbolaSq hyperbolaSq; // 1k 64*16
constinit const AttacksFrom attacksFrom; // 3k 6*64*8
constinit const PiOneMask piOneMask; // 256
constinit const CastlingRules castlingRules; // 128
constinit const PieceCountTable pieceCountTable; // 48 6*8

// global TT instance
Tt the_tt{64 * 1024 * 1024};
TtMeta the_ttMeta;

// global Uci instance
Uci the_uci{std::cout};
