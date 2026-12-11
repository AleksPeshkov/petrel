#include "history.hpp"

class TestRepSide : public RepSide {
public:
    constexpr ZHash zHash2() const { return hisZHash_; }
    constexpr ZHash zHash3() const { return dupZHash_; }
    constexpr auto ringCount() const { return ringCount_; }
    constexpr auto hisCount() const { return hisCount_; }
    constexpr auto dupCount() const { return dupCount_; }
};

class Zt : public Z {
public:
    explicit Zt (_t v) : Z{v} {}
};

void test_repetition_mask() {
    ZHash z1;
    assert (z1.isNone(Zt{1}) && "False positive");

    ZHash z2{z1, Zt{1}};
    assert (!z2.isNone(Zt{1}) && "False negative");
    assert (z2.isNone(Zt{2}) && "False positive");
    assert (z2.isNone(Zt{3}) && "False positive");

    ZHash z3{z2, Zt{2}};
    assert (!z3.isNone(Zt{1}) && "False negative");
    assert (!z3.isNone(Zt{2}) && "False negative");
    assert (z3.isNone(Zt{3}) && "False positive");
}

void test_no_repetition() {
    TestRepSide reps;

    reps.push(Zt{1});
    reps.push(Zt{2});
    reps.push(Zt{3});
    reps.push(Zt{4});

    assert (reps.ringCount() == 4 && "Invalid count of repetitions");
    assert (reps.dupCount() == 0 && "Invalid count of repetitions");

    reps.normalize();

    assert (reps.ringCount() == 4 && "Invalid count of repetitions");
    assert (reps.dupCount() == 0 && "Invalid count of repetitions");
    assert (!reps.has3(Zt{1}) && "Invalid repetition detected");
    assert (!reps.has3(Zt{2}) && "Invalid repetition detected");
}

void test_basic_repetition() {
    TestRepSide reps;
    assert (reps.ringCount() == 0 && "Invalid count of repetitions");
    assert (reps.hisCount() == 0 && "Invalid count of repetitions");

    reps.push(Zt{1});
    reps.push(Zt{2});
    reps.push(Zt{1});
    reps.push(Zt{3});

    assert (reps.ringCount() == 4 && "Invalid count of repetitions");
    assert (reps.hisCount() == 0 && "Invalid count of repetitions");

    reps.normalize();

    assert (reps.ringCount() == 4 && "Invalid count of repetitions");
    assert (reps.dupCount() == 1 && "Invalid count of repetitions");
    assert (reps.has3(Zt{1}) && "Valid repetition not detected");
    assert (!reps.has3(Zt{2}) && "Invalid repetition detected");
    assert (!reps.has3(Zt{3}) && "Invalid repetition detected");
}

void test_multiple_repetitions() {
    TestRepSide reps;

    reps.push(Zt{1});
    reps.push(Zt{65});
    reps.push(Zt{1});
    reps.push(Zt{3});
    reps.push(Zt{65});
    reps.push(Zt{3});
    reps.push(Zt{4});

    reps.normalize();

    assert (reps.dupCount() == 3 && "Invalid count of repetitions");
    assert (reps.has3(Zt{1}) && "Valid repetition not detected");
    assert (reps.has3(Zt{65}) && "Valid repetition not detected");
    assert (reps.has3(Zt{3}) && "Valid repetition not detected");
    assert (!reps.has3(Zt{4}) && "Invalid repetition detected");
}

void test_edge_cases() {
    TestRepSide reps;

    // Zero entries
    assert (!reps.has2(Zt{1}) && "Invalid repetition detected");

    // One entry
    reps.push(Zt{1});
    reps.normalize();
    assert (!reps.has3(Zt{1}) && "Invalid repetition detected");

    // Max entries (50)
    for (int i = 0; i < 50; ++i) {
        reps.push(Zt{static_cast<Z::_t>(i % 2 ? 1 : 65)}); // Alternate between two ZArgs
    }
    reps.normalize();
    assert (reps.ringCount() == 50 && "Invalid count of repetitions");
    assert (reps.hisCount() == 2 && "Invalid count of repetitions");
    assert (reps.has2(Zt{1}) && "Valid repetition not detected");
    assert (!reps.has2(Zt{2}) && "Invalid repetition detected");
    assert (reps.has2(Zt{65}) && "Valid repetition not detected");

    // Buffer wrap-around
    reps = {};
    for (int i = 0; i < 60; ++i) {
        reps.push(Zt{static_cast<Z::_t>(i % 40)});
    }
    reps.normalize();
    assert (reps.ringCount() == 50 && "Invalid count of repetitions");
    assert (reps.hisCount() == 40 && "Invalid count of repetitions");
    assert (reps.dupCount() == 10 && "Invalid count of repetitions");
    assert (!reps.has3(Zt{1}) && "Valid repetition not detected");
    assert (reps.has3(Zt{11}) && "Valid repetition not detected");
    assert (!reps.has3(Zt{21}) && "Invalid repetition detected");
}

void test_zhash_early_exit() {
    TestRepSide reps;

    reps.push(Zt{1});
    reps.push(Zt{2});
    reps.push(Zt{3});
    reps.normalize();

    Zt z4{4};
    assert(reps.zHash2().isNone(z4) && "zHash should not contain Zt{4}");
    assert(!reps.has2(z4) && "Search should exit early and not find Zt{4}");
}

void test_no_false_positive_in_zhash() {
    TestRepSide reps;

    reps.push(Zt{1});
    reps.push(Zt{1 + (1ULL << 40)});
    reps.push(Zt{2});
    reps.normalize();

    Zt z_fake{1 + (1ULL << 30)}; // same hash, not in list
    if (!reps.zHash2().isNone(z_fake)) {
        assert(!reps.has2(z_fake) && "False positive in has()");
    }
}

void test_push_wraparound_consistency() {
    TestRepSide reps;

    for (int i = 0; i < 100; ++i) {
        reps.push(Zt{static_cast<Z::_t>(i % 5)});
    }

    reps.normalize();

    auto h = reps.zHash2();
    assert(h.isNone(Zt{5}) && "Zt{5} should not be in hash");
    assert(!h.isNone(Zt{0}) && "Zt{0} should be in hash");
    assert(!h.isNone(Zt{4}) && "Zt{4} should be in hash");
}

void test_normalize_order() {
    TestRepSide reps;

    reps.push(Zt{1});
    reps.push(Zt{2});
    reps.push(Zt{3});
    reps.push(Zt{1});
    reps.push(Zt{2});
    reps.push(Zt{4});

    reps.normalize();

    assert(reps.has2(Zt{1}) && "Zt{1} should be detected");
    assert(reps.has2(Zt{2}) && "Zt{2} should be detected");
    assert(!reps.has3(Zt{3}) && "Zt{3} should not repeat");
    assert(!reps.has3(Zt{4}) && "Zt{4} should not repeat");
}

void test_rotate_with_repetition() {
    TestRepSide reps;

    for (int i = 0; i < 50; ++i) {
        reps.push(Zt{1});
    }
    for (int i = 0; i < 10; ++i) {
        reps.push(Zt{2});
    }

    reps.normalize();

    assert(reps.ringCount() == 50 && "Repetitions should be found after rotation");
    assert(reps.hisCount() == 2 && "Repetitions should be found after rotation");
    assert(reps.has2(Zt{1}) && "repetition should be detected");
    assert(reps.has2(Zt{2}) && "repetition should be detected");
}

void test_repetitions_two_sides() {
    Repetitions reps;

    reps.push(White, Zt{10});
    reps.push(Black, Zt{10});
    reps.push(White, Zt{20});
    reps.push(Black, Zt{30});
    reps.push(White, Zt{10});
    reps.normalize(Black);

    assert(reps.has2(White, Zt{10}) && "White Zt{10} should be in has2");
    assert(reps.has3(White, Zt{10}) && "White Zt{10} seen twice should be in has3");
    assert(reps.has2(Black, Zt{10}) && "Black Zt{10} should be in has2");
    assert(!reps.has3(Black, Zt{10}) && "Black Zt{10} seen once should not be in has3");
    assert(!reps.has2(Black, Zt{20}) && "White history should not leak to Black");
}

void test_normalize_adjacent_skip() {
    TestRepSide reps;

    // Adjacent identical entries (j = i + 1) are skipped by normalize()
    reps.push(Zt{1});
    reps.push(Zt{1});
    reps.normalize();
    assert(reps.has2(Zt{1}) && "Zt{1} should be in his");
    assert(!reps.has3(Zt{1}) && "Adjacent entries (j = i + 1) should not be marked as dup");

    // Non-adjacent duplicate (j = i + 2) is detected
    reps = {};
    reps.push(Zt{1});
    reps.push(Zt{2});
    reps.push(Zt{1});
    reps.normalize();
    assert(reps.has3(Zt{1}) && "Non-adjacent duplicate (j = i + 2) should be marked as dup");
}

class TestNode : public Node {
    friend class TestSearchRepetitions;

    using Node::childMove;
    using Node::isRepetition;
    using Node::pvPly;
    using Node::childZHash;

    TestNode& child() { return static_cast<TestNode&>(Node::child()); }
    static TestNode& at(Ply p) { return static_cast<TestNode&>(the_uci.searchStack[p]); }

    static void initRoot(std::string_view cmd = "position startpos\n") {
        std::istringstream is{std::string{cmd}};
        the_uci.processInput(is);
        at(0_ply).setPosition(the_uci.position_);
    }
};

class TestSearchRepetitions {
public:
    static void test_search_tree_repetition() {
        TestNode::initRoot();

        // ply 1: 1. Nf3 (creates search position P1)
        TestNode::at(0_ply).child().childMove(G1, F3);
        // ply 2: 1... Nf6
        TestNode::at(1_ply).child().childMove(G1, F3);
        // ply 3: 2. Ng1
        TestNode::at(2_ply).child().childMove(F3, G1);
        // ply 4: 2... Ng8 (returns to ply 0 / root)
        TestNode::at(3_ply).child().childMove(F3, G1);
        // ply 5: 3. Nf3 (returns to ply 1 -> first internal search-tree 2-fold repetition!)
        TestNode::at(4_ply).child().childMove(G1, F3);

        auto& ply3 = TestNode::at(3_ply);
        ply3.pvPly = 3_ply;
        assert(!ply3.isRepetition() && "False positive repetition at ply 3");

        auto& ply5 = TestNode::at(5_ply);
        ply5.pvPly = 5_ply; // PV node
        assert(ply5.isRepetition() && "PV node should detect 2-fold search-tree repetition at ply 5 == ply 1");

        ply5.pvPly = 0_ply; // non-PV node
        assert(ply5.isRepetition() && "Non-PV node should detect 2-fold search-tree repetition at ply 5 == ply 1");
    }

    static void test_search_history_transition() {
        // Case A: Root (ply 0) has occurred ONLY ONCE in game history
        {
            TestNode::initRoot();

            // 1. Nf3 Nf6 2. Ng1 Ng8 -> ply 4 equals root (2nd total occurrence)
            TestNode::at(0_ply).child().childMove(G1, F3); // ply 1
            TestNode::at(1_ply).child().childMove(G1, F3); // ply 2
            TestNode::at(2_ply).child().childMove(F3, G1); // ply 3
            TestNode::at(3_ply).child().childMove(F3, G1); // ply 4 == root

            auto& ply4 = TestNode::at(4_ply);

            ply4.pvPly = 0_ply; // Non-PV node: 2-fold against game history is draw
            assert(ply4.isRepetition() && "Non-PV node should treat 2-fold against root as draw");

            ply4.pvPly = 4_ply; // PV node: 2-fold against game history is NOT yet 3-fold draw
            assert(!ply4.isRepetition() && "PV node should not treat single repeat of root as 3-fold draw");
        }

        // Case B: Root (ply 0) has ALREADY occurred TWICE in game history (1. Nf3 Nf6 2. Ng1 Ng8)
        {
            TestNode::initRoot("position startpos moves g1f3 g8f6 f3g1 f6g8\n");

            // 3. Nf3 Nf6 4. Ng1 Ng8 -> ply 4 equals root (3rd total occurrence!)
            TestNode::at(0_ply).child().childMove(G1, F3); // ply 1
            TestNode::at(1_ply).child().childMove(G1, F3); // ply 2
            TestNode::at(2_ply).child().childMove(F3, G1); // ply 3
            TestNode::at(3_ply).child().childMove(F3, G1); // ply 4 == root

            auto& ply4 = TestNode::at(4_ply);

            ply4.pvPly = 4_ply; // PV node: 3rd total occurrence MUST be draw
            assert(ply4.isRepetition() && "PV node missed 3-fold repetition with game history");

            ply4.pvPly = 0_ply; // Non-PV node: also draw
            assert(ply4.isRepetition() && "Non-PV node missed 3-fold repetition with game history");
        }
    }

    static void test_search_irreversible_move_resets_repetition() {
        TestNode::initRoot();

        TestNode::at(0_ply).child().childMove(G1, F3); // ply 1: 1. Nf3
        TestNode::at(1_ply).child().childMove(E2, E4); // ply 2: 1... e5 (irreversible! resets rule50 & zHash)
        TestNode::at(2_ply).child().childMove(F3, G1); // ply 3: 2. Ng1
        TestNode::at(3_ply).child().childMove(G1, F6); // ply 4: 2... Nf6
        TestNode::at(4_ply).child().childMove(G1, F3); // ply 5: 3. Nf3 (same knight pos as ply 1, but e5 was played)

        auto& ply5 = TestNode::at(5_ply);
        ply5.pvPly = 5_ply;
        assert(!ply5.isRepetition() && "Irreversible move in search should prevent repetition");
    }

};

namespace TestRepetitions {
    void test() {
        test_repetition_mask();
        test_no_repetition();
        test_basic_repetition();
        test_multiple_repetitions();
        test_edge_cases();
        test_zhash_early_exit();
        test_no_false_positive_in_zhash();
        test_push_wraparound_consistency();
        test_normalize_order();
        test_rotate_with_repetition();
        test_repetitions_two_sides();
        test_normalize_adjacent_skip();

        TestSearchRepetitions::test_search_tree_repetition();
        TestSearchRepetitions::test_search_history_transition();
        TestSearchRepetitions::test_search_irreversible_move_resets_repetition();
    }
}
