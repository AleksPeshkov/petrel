#include "nnue.hpp"
#include "Bb.hpp"
#include "Hyperbola.hpp"
#include "PiMask.hpp"
#include "Score.hpp"
#include "Tt.hpp"
#include "Uci.hpp"

/**
* Startup constant initialization
*/
const Nnue nnue;
constexpr const InBetween inBetween; // 32k 64*64*8, used by constexpr CastlingRules
constinit const HyperbolaDir hyperbolaDir; // 4k 64*4*16
constinit const HyperbolaSq hyperbolaSq; // 1k 64*16
constinit const AttacksFrom attacksFrom; // 3k 6*64*8
constinit const PiOneMask piOneMask; // 256
constinit const CastlingRules castlingRules; // 128
constinit const PieceCountTable pieceCountTable; // 48 6*8

// global TT instance
Tt The_transpositionTable{64 * 1024 * 1024};

// global Uci instance
Uci The_uci{std::cout};
