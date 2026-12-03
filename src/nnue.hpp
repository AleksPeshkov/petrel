#ifndef NNUE_HPP
#define NNUE_HPP

#include "simd256.hpp"
#include "Index.hpp"

// NNUE feature layer index
struct Fi : ::Index<Fi, 6*2*64, i16_t> {
    constexpr Fi () : Index{} {}
    constexpr explicit Fi (_t v) : Index{v} {}
    constexpr Fi (Side side, Piece piece, Square sq) : Fi{ static_cast<_t>((+piece*128) + (+side*64) + (+sq)) } {}
    constexpr Fi (Square sqFlip) : Fi{ static_cast<_t>(+sqFlip) } {}

    constexpr Fi operator ^ (Fi mask) const { return Fi{ static_cast<_t>(v_ ^ mask.v_) }; }
    constexpr Fi operator ~ () const { return Fi{ static_cast<_t>(v_ ^ 64) }; } // change side
};

struct CACHE_ALIGN Nnue {
    using _t = i16x16_t;
    static constexpr int Acc_neurons = 1024;

    enum unit_enum { UnitX, UnitY };
    struct UnitIndex : Index<UnitIndex, 2, unit_enum> { constexpr UnitIndex (_t i) : Index{i} {} };

    struct AccIndex : Index<AccIndex, (Acc_neurons / lanes_of<_t>) / UnitIndex::size()> { using Index::Index; }; // 32
    using Acc = array<_t, AccIndex, UnitIndex>;
    using DualAcc = array<Acc, Side>;

    using W0 = array<_t, Fi, AccIndex, UnitIndex>; // QW0 = 2^10
    using W1 = array<_t, Side, AccIndex, UnitIndex>; // QW1 = 2^6 * WDL

    i32_t evaluate(const DualAcc& dacc) const {
        i32x8_t sum11{};
        for (auto side : range<Side>()) {
            for (auto n : range<AccIndex>()) {
                auto x10 = dacc[side][n][UnitX]; // x: QW0 = 2^10
                auto y10 = dacc[side][n][UnitY]; // y: QW0 = 2^10
                auto wx6 = this->w1[side][n][UnitX]; // Wx: QW1 = 2^6 * WDL
                auto wy6 = this->w1[side][n][UnitY]; // Wy: QW1 = 2^6 * WDL

                auto rx10 = relu(x10);
                auto ry10 = relu(y10);
                auto g10 = rx10 - ry10; // sign gate and absolute differencial signal
                auto w6 = g10 > 0 ? wx6 : wy6; // W = rx > ry ? Wx : Wy

                auto s1 = mulhrs_i16(w6, g10); // W * |rx-ry|: 2 * WDL
                auto a11 = madd_i16(s1, g10); // W * (rx-ry)^2 : 2^11 * WDL
                sum11 += a11; // 32 addends per side
            }
        }
        auto output11 = hadd(sum11); // 2^11 * WDL, bias = 0
        auto output = output11 >> 11; // WDL
        return output;
    }

    constexpr void quiet(Acc& current, const Acc& parent, Fi m, Fi sub1, Fi add1) const {
        for (auto n : range<AccIndex>()) {
            for (auto u : range<UnitIndex>()) {
                current[n][u] = adds_i16(parent[n][u], this->w0[add1^m][n][u] - this->w0[sub1^m][n][u]);
            }
        }
    }

    constexpr void capture(Acc& current, const Acc& parent, Fi m, Fi sub1, Fi add1, Fi sub2) const {
        for (auto n : range<AccIndex>()) {
            for (auto u : range<UnitIndex>()) {
                current[n][u] = adds_i16(parent[n][u], this->w0[add1^m][n][u] - this->w0[sub1^m][n][u] - this->w0[sub2^m][n][u]);
            }
        }
    }

    constexpr void castling(Acc& current, const Acc& parent, Fi m, Fi sub1, Fi add1, Fi sub2, Fi add2) const {
        for (auto n : range<AccIndex>()) {
            for (auto u : range<UnitIndex>()) {
                auto s1 = this->w0[add1^m][n][u] - this->w0[sub1^m][n][u];
                auto s2 = this->w0[add2^m][n][u] - this->w0[sub2^m][n][u];
                current[n][u] = adds_i16(parent[n][u], s1 + s2);
            }
        }
    }

    constexpr void update(Acc& current, const array<Fi, PieceList>& fi, int count) const {
        for (auto n : range<AccIndex>()) {
            for (auto u : range<UnitIndex>()) {
                _t a{}; // bias = 0, feature biases embeded into kings weights
                for (int i = 0; i < count; ++i) {
                    a = adds_i16(a, this->w0[ fi[{i}] ][n][u] );
                }
                current[n][u] = a;
            }
        }
    }

    COLD void validate_embedded() const;

private:
    // total 1576960 bytes
    W0 w0; // feature weights, 768*(64*32) = 1572864 bytes, feature biases embeded into kings weights
    W1 w1; // output weights, 2*(64*32) = 4096 bytes
};
extern constinit const Nnue& nnue;

#endif
