#include "Score.hpp"
#include <sstream>
#include <string>
#include <string_view>

using std::cerr;

namespace {

constexpr int MaxMateMoves = Ply::size() / 2;

constexpr Score mateIn(int moves) {
    assert (1 <= moves && moves <= MaxMateMoves);
    return Score{static_cast<score_enum>(MateIn1 - (moves - 1))};
}

constexpr Score matedIn(int moves) {
    assert (0 <= moves && moves <= MaxMateMoves);
    return Score{static_cast<score_enum>(MatedLoss + moves)};
}

void assertScoreEq(Score actual, Score expected, std::string_view msg) {
    if (*actual != *expected) {
        cerr << "FAIL: " << msg
             << " -> expected " << static_cast<int>(*expected)
             << " (" << expected << "), got " << static_cast<int>(*actual)
             << " (" << actual << ")\n";
        assert (false);
    }
}

void assertStrEq(std::string_view actual, std::string_view expected, std::string_view msg) {
    if (actual != expected) {
        cerr << "FAIL: " << msg
             << " -> expected \"" << expected << "\", got \"" << actual << "\"\n";
        assert (false);
    }
}

std::string formatScore(Score s) {
    std::ostringstream oss;
    oss << s;
    return oss.str();
}

void test_score_constants_and_predicates() {
    assert (Score{}.isNone());
    assert (Score{}.isOk());
    assert (!Score{}.hasAny());

    // All mate scores and sentinels must satisfy isMate() and !isEval()
    for (Score s : {
        Score{MatedLoss}, matedIn(1), matedIn(MaxMateMoves), Score{MatedDeepest},
        Score{MateDeepest}, mateIn(MaxMateMoves), mateIn(2), Score{MateIn1}, Score{PlusInfinity}
    }) {
        assert (s.isOk());
        assert (s.hasAny());
        assert (s.isMate());
        assert (!s.isEval());
    }

    // Eval range boundaries and interior values must satisfy isEval() and !isMate()
    for (Score s : {Score{MinEval}, Score{-100_cp}, Score{DrawScore}, Score{100_cp}, Score{MaxEval}}) {
        assert (s.isOk());
        assert (s.hasAny());
        assert (s.isEval());
        assert (!s.isMate());
    }

    // Symmetry checks
    assert (-static_cast<int>(MatedLoss) == static_cast<int>(PlusInfinity));
    assert (-static_cast<int>(MatedDeepest) == static_cast<int>(MateDeepest));
    assert (-static_cast<int>(MinEval) == static_cast<int>(MaxEval));
    assert (static_cast<int>(MateIn1) == static_cast<int>(PlusInfinity) - 1);
}

void test_score_pack_unpack() {
    constexpr Score samples[] = {
        Score{}, Score{MatedLoss}, matedIn(1), matedIn(MaxMateMoves), Score{MatedDeepest},
        Score{MinEval}, Score{-100_cp}, Score{DrawScore}, Score{100_cp}, Score{MaxEval},
        Score{MateDeepest}, mateIn(MaxMateMoves), mateIn(2), Score{MateIn1}, Score{PlusInfinity}
    };

    for (Score s : samples) {
        u32_t packed = s.pack<u32_t>(5);
        Score unpacked = Score::unpack(packed, 5);
        assert (*unpacked == *s);
    }
}

void test_score_transitions() {
    struct TransitionCase {
        Score input;
        Score expectedParent;
        Score expectedChild;
        Score expectedAlpha;
        Score expectedBeta;
        std::string_view label;
    };

    constexpr TransitionCase cases[] = {
        {matedIn(1),                mateIn(2),            Score{MateIn1},         Score{MateIn1},         Score{MateIn1},         "MatedIn(1)"},
        {matedIn(MaxMateMoves - 1), mateIn(MaxMateMoves), mateIn(MaxMateMoves-1), mateIn(MaxMateMoves-1), mateIn(MaxMateMoves-1), "MatedIn(Max-1)"},
        {matedIn(MaxMateMoves),     Score{MateDeepest},   mateIn(MaxMateMoves),   mateIn(MaxMateMoves),   mateIn(MaxMateMoves),   "MatedIn(Max)"},
        {Score{MatedDeepest},       Score{MateDeepest},   Score{MateDeepest},     Score{MateDeepest},     Score{MateDeepest},     "MatedDeepest"},
        {Score{MinEval},            Score{MaxEval},       Score{MaxEval},         Score{MaxEval},         Score{MaxEval},         "MinEval"},
        {Score{-100_cp},            Score{100_cp},        Score{100_cp},          Score{100_cp},          Score{100_cp},          "-100cp"},
        {Score{DrawScore},          Score{DrawScore},     Score{DrawScore},       Score{DrawScore},       Score{DrawScore},       "0cp"},
        {Score{100_cp},             Score{-100_cp},       Score{-100_cp},         Score{-100_cp},         Score{-100_cp},         "+100cp"},
        {Score{MaxEval},            Score{MinEval},       Score{MinEval},         Score{MinEval},         Score{MinEval},         "MaxEval"},
        {Score{MateDeepest},        Score{MatedDeepest},  Score{MatedDeepest},    Score{MatedDeepest},    Score{MatedDeepest},    "MateDeepest"},
        {mateIn(MaxMateMoves),      matedIn(MaxMateMoves),matedIn(MaxMateMoves-1),matedIn(MaxMateMoves-1),matedIn(MaxMateMoves-1),"MateIn(Max)"},
        {mateIn(2),                 matedIn(2),           matedIn(1),             matedIn(1),             matedIn(1),             "MateIn(2)"},
        {Score{MateIn1},            matedIn(1),           Score{MatedLoss},       Score{MatedLoss},       Score{MatedLoss},       "MateIn(1)"},
    };

    for (const auto& tc : cases) {
        assertScoreEq(tc.input.toParent(), tc.expectedParent, tc.label);
        assertScoreEq(tc.input.toChild(),  tc.expectedChild,  tc.label);
        assertScoreEq(tc.input.toAlpha(),  tc.expectedAlpha,  tc.label);
        assertScoreEq(tc.input.toBeta(),   tc.expectedBeta,   tc.label);
    }

    // Extreme boundary transitions (MatedLoss has no child; PlusInfinity has no parent/child)
    assertScoreEq(Score{MatedLoss}.toParent(),   Score{MateIn1},      "MatedLoss.toParent()");
    assertScoreEq(Score{MatedLoss}.toBeta(),     Score{PlusInfinity}, "MatedLoss.toBeta()");
    assertScoreEq(Score{PlusInfinity}.toAlpha(), Score{MatedLoss},    "PlusInfinity.toAlpha()");
}

void test_mate_backup_and_tt_grafting_saturation() {
    // 1. Exact checkmate at Ply::last() traces back to root without touching eval domain
    Score sOdd{MatedLoss};
    for (int ply = +Ply::last(); ply > 0; --ply) {
        sOdd = sOdd.toParent();
        assert (sOdd.isMate());
    }
    assertScoreEq(sOdd, mateIn(MaxMateMoves), "Checkmate at Ply::last() -> root");

    // 2. Exact checkmate at Ply::last() - 1 traces back to root
    Score sEven{MatedLoss};
    for (int ply = +Ply::last() - 1; ply > 0; --ply) {
        sEven = sEven.toParent();
        assert (sEven.isMate());
    }
    assertScoreEq(sEven, matedIn(MaxMateMoves - 1), "Checkmate at Ply::last()-1 -> root");

    // 3. TT-grafted mate chain deeper than Ply::size() saturates at MateDeepest / MatedDeepest
    Score grafted{MatedLoss};
    for (int ply = +Ply::last() * 3; ply > 0; --ply) {
        grafted = grafted.toParent();
        assert (grafted.isMate());
        assert (!grafted.isEval());
    }
    assert (grafted == Score{MateDeepest} || grafted == Score{MatedDeepest});
}

void test_zero_window_and_minus1() {
    assertScoreEq(Score{PlusInfinity}.minus1(), Score{MateIn1},      "PlusInfinity.minus1()");
    assertScoreEq(Score{MateIn1}.minus1(),      mateIn(2),           "MateIn1.minus1()");
    assertScoreEq(mateIn(MaxMateMoves).minus1(),Score{MateDeepest},  "MateIn(Max).minus1()");
    assertScoreEq(Score{MateDeepest}.minus1(),  Score{MaxEval},      "MateDeepest.minus1()");
    assertScoreEq(Score{100_cp}.minus1(),       Score{99_cp},        "100cp.minus1()");
    assertScoreEq(Score{DrawScore}.minus1(),    Score{-1_cp},        "0cp.minus1()");
    assertScoreEq(Score{MinEval}.minus1(),      Score{MatedDeepest}, "MinEval.minus1()");
    assertScoreEq(Score{MatedDeepest}.minus1(), matedIn(MaxMateMoves),"MatedDeepest.minus1()");
    assertScoreEq(matedIn(1).minus1(),          Score{MatedLoss},    "MatedIn(1).minus1()");

    // Simulate zero-window sibling setup across all valid searchable parent alphas [MatedLoss .. MateIn1 - 1]
    for (int a = MatedLoss; a < MateIn1; ++a) {
        Score parentAlpha{static_cast<score_enum>(a)};
        Score childBeta = parentAlpha.toBeta();
        assert (childBeta.hasAny());
        Score childAlpha = childBeta.minus1();
        assert (childAlpha.hasAny());
        assert (childAlpha < childBeta);
    }
}

void test_uci_formatting() {
    assertStrEq(formatScore(Score{}),             "",             "NoScore output");
    assertStrEq(formatScore(Score{DrawScore}),    " score cp 0",  "DrawScore output");
    assertStrEq(formatScore(Score{MaxEval}),      " score cp " + std::to_string(+MaxEval), "MaxEval output");
    assertStrEq(formatScore(Score{MinEval}),      " score cp " + std::to_string(+MinEval), "MinEval output");

    assertStrEq(formatScore(Score{MateIn1}),           " score mate 1",  "MateIn(1) output");
    assertStrEq(formatScore(mateIn(2)),                " score mate 2",  "MateIn(2) output");
    assertStrEq(formatScore(mateIn(MaxMateMoves)),     " score mate " + std::to_string(MaxMateMoves),      "MateIn(Max) output");
    assertStrEq(formatScore(Score{MateDeepest}),       " score mate " + std::to_string(MaxMateMoves + 1),  "MateDeepest output");
    assertStrEq(formatScore(Score{MatedLoss}),         " score mate 0",  "MatedLoss output");
    assertStrEq(formatScore(matedIn(1)),               " score mate -1", "MatedIn(1) output");
    assertStrEq(formatScore(matedIn(MaxMateMoves)),    " score mate -" + std::to_string(MaxMateMoves),     "MatedIn(Max) output");
    assertStrEq(formatScore(Score{MatedDeepest}),      " score mate -" + std::to_string(MaxMateMoves + 1), "MatedDeepest output");
}

} // namespace

namespace TestMateScore {
    void test() {
        test_score_constants_and_predicates();
        test_score_pack_unpack();
        test_score_transitions();
        test_mate_backup_and_tt_grafting_saturation();
        test_zero_window_and_minus1();
        test_uci_formatting();
    }
}
