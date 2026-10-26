#include "search.hpp"
#include "Position_impl.hpp"
#include "Tt.hpp"
#include "Uci.hpp"

struct TtRecord;

// 8 bytes
class TtEntry {
    using _t = u64_t;

    enum {
        ShiftZLow  = 0, // lowest 3 Zobrist check bits, which are not used in bucket addressing (Align = 8 bytes)
        ShiftDraft = 3, // not used in detection
        ShiftAge   = ShiftDraft + Ply::bit_width(), // not used in detection
        ShiftScore = ShiftAge   + TtAge::bit_width(), // weak detection (only mate distance validation)
        ShiftEval  = ShiftScore + Score::bit_width(), // very strong when inCheck
        ShiftMove  = ShiftEval  + Eval::bit_width(), // strong collision detection, except CanBeKiller bit
        ShiftBound = ShiftMove  + TtMove::bit_width(), // 1/4 chance of detection
        ShiftZHigh = ShiftBound + Bound::bit_width(), // start of upper 12 Zobrist check bits
    };
    static_assert(ShiftZHigh <= 64, "TtEntry fields exceed 64 bits");

#ifndef NDEBUG
    union {
        _t v_;
        struct PACKED {
            Z::_t zlo       : ShiftDraft; // should be 0
            Ply::_t draft   : Ply::bit_width();
            TtAge::_t age   : TtAge::bit_width();
            Score::_t score : Score::bit_width();
            Eval::_t eval   : Eval::bit_width();
            Square::_t to   : Square::bit_width();
            Square::_t from : Square::bit_width();
            CanBeKiller killer : 1;
            Bound::_t bound : Bound::bit_width();
            Z::_t zhi       : (64 - ShiftZHigh); // should be 0
        } u;
    };
    static_assert (sizeof(u) == sizeof(v_));
#else
    _t v_;
#endif

    enum : _t {
        ZEncodeMask = ~::mask<_t>(ShiftScore) | ::mask<_t>(ShiftDraft),
        ZKeyMask    = ~::mask<_t>(ShiftZHigh) | ::mask<_t>(ShiftDraft),
        ZBoundMask = Bound(ExactBound).pack<_t>(ShiftBound),
    };

    constexpr explicit TtEntry(_t v) : v_{v} {}

public:
    constexpr TtEntry () : v_{0} {}

    constexpr TtEntry (
        Score _score,
        Bound _bound,
        Ply _draft,
        TtMove _ttMove,
        Eval _staticEval
    ) : v_{
          _ttMove.pack<_t>(ShiftMove)
        | _staticEval.pack<_t>(ShiftEval)
        | _score.pack<_t>(ShiftScore)
        | _bound.pack<_t>(ShiftBound)
        | _draft.pack<_t>(ShiftDraft)
        | the_ttMeta.age().pack<_t>(ShiftAge)
    } {
        static_assert (sizeof(TtEntry) == sizeof(u64_t));
        assert (the_ttMeta.age().is(age()));
        assert (score() == _score);
        assert (bound().is(_bound));
        assert (draft() == _draft);
        assert (ttMove() == _ttMove);
        assert (*staticEval() == *_staticEval);
    }

    //TRICK: check hash key bits and bound().isAny() in one conditional
    constexpr bool isHit() const { return !(v_ & ZKeyMask) && (v_ & ZBoundMask); }
    constexpr bool isOk(bool inCheck) const { return inCheck ? staticEval().isNone() : staticEval().hasAny(); }

    // replacement weight, the higher the more valuable entry
    constexpr TtAge age() const { return TtAge::unpack(v_, ShiftAge); }
    constexpr int weight() const { return (the_ttMeta.age().isFresh(age()) << Ply::bit_width()) | +draft(); }

    constexpr Score score() const { return Score::unpack(v_, ShiftScore); }
    constexpr Bound bound() const { return Bound::unpack(v_, ShiftBound); }
    constexpr Ply draft() const { return Ply::unpack(v_, ShiftDraft); }
    constexpr TtMove ttMove() const { return TtMove::unpack(v_, ShiftMove); }
    constexpr Eval staticEval() const { return Eval::unpack(v_, ShiftEval); }

    void refresh(TtEntry* p_ttEntry, Z z) {
        auto metaAge = the_ttMeta.age();
        if (!metaAge.is(age())) {
            v_ ^= age().pack<_t>(ShiftAge); // clear previous
            v_ |= metaAge.pack<_t>(ShiftAge); // set new value
            write(p_ttEntry, z);
        }
    }

    static TtEntry read(TtEntry* p_ttEntry, Z z) {
        ++the_ttMeta.reads;
        _t raw = std::bit_cast<std::atomic<_t>*>(p_ttEntry)->load(std::memory_order_relaxed);
        return TtEntry{ raw ^ (z & ZEncodeMask) };
    }

    void write(TtEntry* p_ttEntry, Z z) const {
        _t raw = this->v_ ^ (z & ZEncodeMask);
        std::bit_cast<std::atomic<_t>*>(p_ttEntry)->store(raw, std::memory_order_relaxed);
        ++the_ttMeta.writes;
    }

    static constexpr TtRecord probe(TtEntry* p_ttEntry, Z z);
};

struct TtRecord { TtEntry ttEntry; TtEntry* p_ttEntry; bool ttHit; };
constexpr TtRecord TtEntry::probe(TtEntry* p_ttEntry, Z z) {
    // direct entry
    auto ttEntry = read(p_ttEntry, z);
    if (ttEntry.isHit()) { return {ttEntry, p_ttEntry, true}; }

    // other entry
    auto p_ttEntry2 = std::bit_cast<TtEntry*>(std::bit_cast<std::uintptr_t>(p_ttEntry) ^ sizeof(TtEntry));
    auto ttEntry2 = read(p_ttEntry2, z);
    if (ttEntry2.isHit()) { return {ttEntry2, p_ttEntry2, true}; }

    // overwrite the only non fresh entry or shallower or direct
    //TRICK: zeroed entry is never fresh
    if (ttEntry.weight() <= ttEntry2.weight()) {
        return {ttEntry, p_ttEntry, false};
    } else {
        return {ttEntry2, p_ttEntry2, false};
    }
}

void SearchLimits::assertNodesOk() const {
    assert (0 <= quotaCounter_);
    //assert (quotaCounter_ < static_cast<int>(quotaLimit_));
    //assert (0 <= nodes);
    assert (nodes_ <= nodesLimit_);
    assert (static_cast<decltype(nodesLimit_)>(quotaCounter_) <= nodes_);
}

ReturnStatus SearchLimits::refreshQuota() {
    assertNodesOk();

    // expected nodesQuata_ == 0
    nodes_ -= quotaCounter_;
    //quotaCounter_ = 0; // keeps invariant, but redundant

    auto remainingLimit = nodesLimit_ - nodes_;
    if (remainingLimit >= quotaLimit_) {
        quotaCounter_ = quotaLimit_;
    }
    else {
        quotaCounter_ = static_cast<decltype(quotaCounter_)>(remainingLimit);
        if (quotaCounter_ == 0) {
            // `go nodes` limit reached
            assertNodesOk();
            return ReturnStatus::Stop;
        }
    }

    assert (0 < quotaCounter_); assert (quotaCounter_ <= static_cast<int>(quotaLimit_));
    nodes_ += quotaCounter_; // allocate new nodesQuota

    return lastDeadlineReached();
}

template <SearchLimits::time_quota_enum TimeQuota>
ReturnStatus SearchLimits::reachedTime() const {
    if (stop_.load(std::memory_order_seq_cst)) { return ReturnStatus::Stop; } // unconditional stop
    if (timePool_ == UnlimitedTime || pondering_.load(std::memory_order_relaxed)) { return ReturnStatus::Continue; }
    if (getNodes() < quotaLimit_) { return ReturnStatus::Continue; } // avoid early time check throttling

    auto timePool = timePool_;
    if (timeStrategy_ != ExactTime) {
        int timeQuota = TimeQuota;
        if (TimeQuota != MaxQuota) { timeQuota += lowMaterialQuotaBonus_; }

        timePool *= +timeStrategy_ * timeQuota;
        timePool /= +HardMove * MaxQuota; // 512
    }

    auto remainingTime = timePool - ::elapsedSince(searchStartTime_);
    if (remainingTime < QuotaSmallTime) { quotaLimit_ = QuotaLimitSmall; }
    return remainingTime > TimeInterval{} ? ReturnStatus::Continue : ReturnStatus::Stop;
}
ReturnStatus SearchLimits::lastDeadlineReached() const { return reachedTime<MaxQuota>(); }
ReturnStatus SearchLimits::iterationDeadlineReached() const { return reachedTime<IterationQuota>(); }

ReturnStatus SearchLimits::updateTimeStrategy(const PrincipalVariation& pv) {
    if (timeStrategy_ == ExactTime) { return ReturnStatus::Continue; }

    auto bestMove = pv.move();
    auto score = pv.score();
    auto depth = pv.depth();

    if (!lastMove_) {
        lastMove_ = bestMove;
    } else {
        if (lastMove_ != bestMove) {
            lastMove_ = bestMove;
            timeStrategy_ = HardMove; // best root move just have changed
            hardMoveDepth_ = depth;
        } else if (lastScore_.isEval() && score.isEval() && Eval{score}+40_cp <= lastScore_) {
            timeStrategy_ = HardMove; // root score have dropped
            hardMoveDepth_ = depth;
        } else if (timeStrategy_ == HardMove && hardMoveDepth_ + 2_ply <= depth) {
            timeStrategy_ = NormalMove; // no negative factors during full iteration
        }
    }

    lastScore_ = score;

    // good place to check time as there are no wasted search nodes
    // and timeStrategy_ just possibly changed
    return lastDeadlineReached();
}

void Node::assertOk() const {
    assert (alpha.hasAny());
    assert (beta.hasAny());
    assert (alpha < beta);
    assert (isPv() || alpha == beta.minus1());
    assert (!isPv() || alpha <= beta.minus1());
    assert (!currentMove || isPseudoLegal(currentMove));
    assert (!bestMove || isPseudoLegal(bestMove));
    assert (pvPly <= ply);
    assert (!the_uci.pv.isFollowing() || isPv());

    assert (bound);
    if (score.hasAny()) {
        assert (!(score < alpha) || bound.has(FailLow));
        assert (!(beta <= score) || bound.has(FailHigh));
    }
}

ReturnStatus Node::negamax(Ply R) {
    assertOk();
    child().depth = depth - R; //TRICK: saturation math >= 0
    child().generateMoves();
    RETURN_IF_STOP (child().search());
    child().assertOk();
    assertOk();

    auto childScore = child().score.toParent();

    if (childScore <= alpha) {
        if (score.isNone() || score < childScore) {
            score = childScore;
            assert (bound.is(FailLow));
        }
    } else {
        // do not use R param as actual reduction can differ
        auto childR = child().currentR();

        // full depth research (unless it was a null move search or final position)
        if (currentMove && childR >= 2_ply) {
            if (child().isPv()) {
                // rare case (the first move from PV with reduced depth)
                child().alpha = beta.toAlpha();
                assert (child().beta == alpha.toBeta());
            } else {
                assert (child().alpha == child().beta.minus1());
            }
            child().assertOk();
            return negamax();
        }

        if (beta <= childScore) {
            score = childScore;
            bound = ~child().bound;
            assert (bound.has(FailHigh));
            // !currentMove after NMP
            if (currentMove) {
                bestMove = currentMove;
                saveHistory();
            }
            assertOk();
            return ReturnStatus::Cutoff;
        }

        assert (childR <= 1_ply);
        assert (alpha < childScore && childScore < beta);
        assert (isPv()); // alpha < childScore < beta, so current window cannot be zero
        assert (currentMove); // null move in PV is not allowed

        if (!child().isPv()) {
            child().pvPly = child().ply;
            assert (child().isPv());
            child().alpha = beta.toAlpha();
            assert (child().beta == alpha.toBeta());
            // Principal Variation Search (PVS) research with full window and full depth
            return negamax();
        }

        assert (child().bound.is(ExactBound));
        score = childScore;
        bound = ExactBound;
        assert (currentMove); // null move in PV is not allowed
        bestMove = currentMove;

        the_uci.pv.set(ply, bestMove);

        if (isRoot()) {
            the_uci.pv.set(depth-1_ply); // unfinished iteration, so report depth-1
            the_uci.pv.set(score);

            RETURN_IF_STOP (the_uci.limits.updateTimeStrategy(the_uci.pv));

            if (depth > 1_ply) { the_uci.info_pv(); }
        }

        alpha = score;
        assert (alpha < beta);
        if (MateIn1 <= alpha) {
            saveHistory();
            return ReturnStatus::Cutoff;
        }
        child().beta = alpha.toBeta();
    }

    // set zero window for the next sibling move search
    child().alpha = child().beta.minus1(); // can be either 1 centipawn or 1 mate distance ply
    child().pvPly = pvPly;

    assert (child().beta == alpha.toBeta());
    child().assertOk();
    return ReturnStatus::Continue;
}

ReturnStatus Node::search() {
    deepNode = {depth > ply ? DeepNode : ShallowNode};
    baseR = Ply{+depth / 8};
    staticEval  = {};
    eval = {};
    score = {};
    bound = FailLow;
    currentMove = {};
    bestMove = {};

    if (!isRoot()) {
        if (inCheck()) {
            auto movesTotal = movesLeft();
            if (movesTotal == 0) {
                // checkmate
                score = MatedLoss;
                bound = ExactBound;
                assert (!currentMove);
                return ReturnStatus::Continue;
            } else if (depth <= 3_ply && movesTotal == 1) {
                // single reply extension
                depth += 1_ply;
            }

            // check extension
            depth += 1_ply;
        }

        if (isRepetition() || rule50().isDraw() || isDrawMaterial()) {
            score = DrawScore;
            bound = ExactBound;
            assert (!currentMove);
            return ReturnStatus::Continue;
        }

        // mate-distance pruning
        if (MateIn1 <= alpha) {
            score = alpha;
            bound = FailLow;
            assert (!currentMove);
            return ReturnStatus::Continue;
        }
    }

    assertOk();

    // lookup Transposition Table
    do {
        assert (staticEval.isNone());
        assert (eval.isNone());
        assert (score.isNone());
        assert (!bestMove);

        auto [ttEntry, p, ttHit] = TtEntry::probe(p_ttEntry, z());
        p_ttEntry = p; // pointer where to write current node

        if (the_uci.pv.isFollowing()) {
            bestMove = the_uci.pv.followMove(ply);
            assert (isPv());
            assert (isPossibleMove(bestMove));
            assert (isRoot() || parent().currentMove == the_uci.pv.move(parent().ply));

            if (!inCheck()) { eval = staticEval = evaluate(); }
            break;
        }

        if (!ttHit) {
            if (!inCheck()) { eval = staticEval = evaluate(); }
            break;
        }

        auto ttMove{ ttEntry.ttMove() };
        if (!ttMove) {
            if (!ttEntry.bound().is(FailLow)) [[unlikely]] {
                ++the_ttMeta.collisions;
                if (!inCheck()) { eval = staticEval = evaluate(); }
                break;
            }
        } else {
            if (!isPossibleMove(ttMove.from(), ttMove.to())) [[unlikely]] {
                ++the_ttMeta.collisions;
                if (!inCheck()) { eval = staticEval = evaluate(); }
                break;
            }
            bestMove = toMove(ttMove);
        }

        if (!ttEntry.isOk(inCheck())) [[unlikely]] {
            ++the_ttMeta.collisions;
            bestMove = {};
            if (!inCheck()) { eval = staticEval = evaluate(); }
            break;
        }

        ++the_ttMeta.hits;

        Bound ttBound = ttEntry.bound();
        Score ttScore = ttEntry.score();

        if (!isPv() && depth <= ttEntry.draft() &&
            ttBound.has(beta <= ttScore ? FailHigh : FailLow) // Exact is both
        ) {
            score = ttScore;
            bound = ttBound;
            ttEntry.refresh(p_ttEntry, z());
            assertOk();
            return ReturnStatus::Continue;
        }

        if (!inCheck()) {
            Eval ttEval = ttEntry.staticEval();
            if (deepNode) {
                staticEval = evaluate();
                if (staticEval != ttEval) [[unlikely]] {
                    ++the_ttMeta.collisions;
                    bestMove = {};
                    if (!inCheck()) { eval = staticEval = evaluate(); }
                    break;
                }
            } else {
                staticEval = ttEval; // reuse saved staticEval
            }

            if (ttScore.isEval() && ttBound.has(staticEval <= ttScore ? FailHigh : FailLow) // Exact is both
            ) {
                eval = Eval{ttScore};
            } else {
                eval = staticEval;
            }
        }
    } while(false);

    assert ((inCheck() && staticEval.isNone()) || (!inCheck() && staticEval.hasAny()));
    assert (!bestMove || isPossibleMove(bestMove));

    if (!isPv() && !inCheck() && depth < 4_ply && MinEval <= beta && beta <= eval) {
        // Static Null Move Pruning (Reverse Futility Pruning), including QS standpat
        constexpr std::array<Eval, 4> rfpMargins{ 0_cp, 50_cp, 150_cp, 200_cp };
        if (beta <= eval - rfpMargins[+depth]) {
            score = eval;
            bound = FailHigh;
            assert (!currentMove);
            return ReturnStatus::Continue;
        }
    }

    if (ply == Ply::last()) {
        // no room to search deeper
        score = inCheck() ? Score{DrawScore} : eval;
        bound = beta <= score ? FailHigh : alpha < score ? ExactBound : FailLow;
        assert (!currentMove);
        return ReturnStatus::Continue;
    }

// search all moves:

    // prepare empty child node to make moves into
    child().clearNode();

    if (depth.isNone() && !inCheck()) {
        return quiescence();
    }

    assert (!currentMove);

    if (!isPv() && !inCheck()) {
        if (depth < 4_ply) {
            constexpr std::array<Eval, 4> fpMargins{ 0_cp, 50_cp, 250_cp, 350_cp };
            if (eval + fpMargins[+depth] < alpha && alpha <= MaxEval) {
                // Razoring
                return quiescence();
            }
        }

        // Null Move Pruning
        if (
            depth >= 2_ply // overhead higher then gain at very low depth
            && _(My).material().canNullMove() // avoid null move in late endgame
            && MinEval <= beta && beta <= eval
        ) {
            RETURN_CUTOFF (searchNullMove());
        }
    }

    // trying TT move first
    if (bestMove) {
        RETURN_CUTOFF (searchMove(bestMove));
    }
    assert (!the_uci.pv.isFollowing());

    if (isRoot()) {
        for (auto move : the_uci.rootBestMoves) {
            if (!move) { break; }
            RETURN_CUTOFF (searchIfPossible(move));
        }
    }

    RETURN_CUTOFF (goodCaptures(_(Op).nonKing()));

    if (inCheck()) {
        if (hasParent()) { //TODO: use game history move when root in check
            RETURN_CUTOFF (searchIfPossible(
                the_uci.inCheckKillers[colorToMove()][_(My).sqKing()][checkFrom()]
            ));
        }
    } else {
        RETURN_CUTOFF (searchIfPossible(killers[0]));

        auto counterMove = hasParent() ? parent().currentMove : Move{}; //TODO: use game history move
        if (counterMove) {
            RETURN_CUTOFF (historyMove<Counter>(counterMove, deepNode)); // ply-1
        }

        auto followupMove = hasAncestor(2_ply) ? ancestor(2_ply).currentMove : Move{}; //TODO: use game history move
        if (followupMove) {
            RETURN_CUTOFF (historyMove<Followup>(followupMove, deepNode)); // ply-2
        }

        RETURN_CUTOFF (searchIfPossible(killers[1]));

        if (counterMove) {
            RETURN_CUTOFF (historyMove<Counter>(counterMove, deepNode)); // ply-1
        }
        if (followupMove) {
            RETURN_CUTOFF (historyMove<Followup>(followupMove, deepNode)); // ply-2
        }
    }

    do {
        // going to search only non-captures, mask out remaining unsafe captures to avoid redundant safety checks
        //TRICK: ~ is not a negate bitwise operation but byteswap -- flip opponent's bitboard
        //TODO: mask out pinned enemy pawns
        const Bb bbAvoid{ ~(_(Op).bbPawnAttacks() | _(Op).bbSide()) };
        PiMask safePieces = {}; // pieces on safe squares

        // officers (Q, R, B/N order) moves from unsafe to safe squares
        for (Pi pi : _(My).officers().mostValuable()) {
            Square from{ _(My).sq(pi) };

            if (!bbAttacked().has(from)) {
                // piece is not attacked at all
                safePieces += PiMask{pi};
                continue;
            }

            assert (_(Op).attackersTo(~from));

            if (!_(Op).attackersTo(~from).has(_(Op).lessOrEqualValue(_(My).piece(pi)))) {
                // attacked by more valuable attacker

                if (_(My).bbPawnAttacks().has(from) || safeForMe(from)) {
                    // piece is protected
                    safePieces += PiMask{pi};
                    continue;
                }
                //TODO: try protecting moves of other pieces
            }

            RETURN_CUTOFF (goodNonCaptures(pi, bbMovesOf(pi) % bbAvoid, 2_ply));
        }

        // safe passed pawns moves
        for (Square from : bbPassedPawns() % Bb{Rank7}) {
            for (Square to : bbMovesOf( _(My).pi(from) )) {
                if (_(My).bbPawnAttacks().has(to) || !safeForOp(to)) {
                    RETURN_CUTOFF (searchMove(from, to, from.isOn(Rank6) ? 1_ply : 2_ply));
                }
            }
        }

        // safe pawns pushes attacking non-pawns
        RETURN_CUTOFF (goodPawnsMovesTo(~(_(Op).bbSide() - _(Op).bbPawns()), 2_ply));

        if (depth <= 1_ply && !inCheck() && movesMade() >= 3) { break; }

        if (depth >= 6_ply && movesMade() >= 5) { baseR += 1_ply; } // LMR

        // safe officers moves
        for (Pi pi : safePieces.leastValuable()) {
            RETURN_CUTOFF (goodNonCaptures(pi, bbMovesOf(pi) % bbAvoid, 3_ply));
        }

        if (depth <= 2_ply && !inCheck() && (!isPv() || movesMade() > 0)) { break; }

        // king quiet moves (always safe), castling is a rook move
        {
            Square from{ _(My).sqKing() };
            for (Square to : bbMovesOf(PiKing)) {
                RETURN_CUTOFF (searchMove(from, to, 3_ply));
            }
        }

        // remaining (losing) queen promotion moves
        for (Pi pi : _(My).promotables()) {
            Square from{ _(My).sq(pi) };
            Square to{ from.file(), Rank8 };
            RETURN_CUTOFF (searchIfPossible(toMove(from, to, CanBeKiller::Yes), 3_ply));
        }

        // unsafe (losing) captures (N/B, R, Q order)
        for (Pi pi : _(My).officers().leastValuable()) {
            Square from{ _(My).sq(pi) };
            //TRICK: not and_not, but AND with flipped opponent's bitboard
            for (Square to : bbMovesOf(pi) & ~_(Op).bbSide()) {
                RETURN_CUTOFF (searchMove(from, to, 3_ply));
            }
        }

        // all remaining pawn moves:
        // all underpromotions, losing passed pawns moves, the rest pawns moves
        for (Square from : _(My).bbPawns()) {
            for (Square to : bbMovesOf( _(My).pi(from) )) {
                RETURN_CUTOFF (searchMove(from, to, 3_ply));
            }
        }

        if (depth <= 4_ply && !inCheck() && (!isPv() || movesMade() > 0)) { break; }

        // unsafe (losing) non-captures (N/B, R, Q order)
        for (Pi pi : _(My).officers().leastValuable()) {
            Square from{ _(My).sq(pi) };
            for (Square to : bbMovesOf(pi)) {
                RETURN_CUTOFF (searchMove(from, to, 4_ply));
            }
        }
    } while (false);

    if (movesMade() == 0) {
        if (movesLeft() == 0) {
            // stalemate
            assert (!inCheck());
            score = DrawScore;
            bound = ExactBound;
            assert (!currentMove);
            return ReturnStatus::Continue;
        }

        // not stalemate, all moves pruned
        assert (!inCheck());
        if (score.isNone()) { score = alpha; } // !score.none() if null move happened (null move not counted in movesMade())
        assert (bound.is(FailLow));
        assert (!bestMove);
        assert (!currentMove);
        return ReturnStatus::Continue;
    }

    if (bound.is(ExactBound)) {
        assert (isPseudoLegal(bestMove));
        saveHistory();
        if (isRoot()) { ::insert_unique_compact(the_uci.rootBestMoves, bestMove); }
    } else {
        assert (bound.is(FailLow));
        assert (!bestMove || isPseudoLegal(bestMove));
        assert (depth.hasAny());
        saveNode();
    }
    return ReturnStatus::Continue;
}

// safe pawns pushes attacking non-pawns
ReturnStatus Node::goodPawnsMovesTo(Bb target, Ply R) {
    Bb totallySafe{ (Bb::full() % bbAttacked()) | (_(My).bbPawnAttacks() % ~_(Op).bbPawnAttacks()) };

    Bb canAttackFrom{ (target.backwardDiag() % bbBoth(My)).backward() }; // squares from where pawns can move to attack target
    for (Square from : _(My).bbPawns() & canAttackFrom) {
        Square to{ from.forward() }; assert (!bbBoth(My).has(to));
        if ( bbMovesOf(_(My).pi(from)).has(to) && (totallySafe.has(to) || !safeForOp(to)) ) {
            RETURN_CUTOFF (searchMove(from, to, R));
        }
    }

    // double push attacks
    canAttackFrom = (canAttackFrom % bbBoth(My)).backward() & Bb{Rank2};
    for (Square from : _(My).bbPawns() & canAttackFrom) {
        assert (!bbBoth(My).has({from.file(), Rank3}));
        Square to{ from.file(), Rank4 }; assert (!bbBoth(My).has(to));
        if ( bbMovesOf(_(My).pi(from)).has(to) && (totallySafe.has(to) || !safeForOp(to)) ) {
            RETURN_CUTOFF (searchMove(from, to, R));
        }
    }

    return ReturnStatus::Continue;
}

ReturnStatus Node::goodNonCaptures(Pi pi, Bb bbMoves, Ply R) {
    Piece piece{ _(My).piece(pi) }; assert (!piece.is(Pawn));
    PiMask opLessValue{ _(Op).lessValue(piece) };

    Square from{ _(My).sq(pi) };
    for (Square to : bbMoves) {
        assert (!_(Op).bbPawnAttacks().has(~to));
        assert (isQuietMove(pi, to));

        if (bbAttacked().has(to)) {
            if (_(Op).attackersTo(~to) & opLessValue) {
                continue; // square defended by less valued opponent's piece
            }
            if (!(_(My).bbPawnAttacks().has(to) || safeForMe(to))) {
                continue; // skip move to the defended square
            }
        }

        RETURN_CUTOFF (searchMove(from, to, R));
    }

    return ReturnStatus::Continue;
}

ReturnStatus Node::quiescence() {
    assertOk();
    assert (!inCheck());

    // PV stand pat
    if (the_uci.pv.isFollowing()) {
        the_uci.pv.stopFollowing();
        score = the_uci.pv.score(ply);
        bound = ExactBound;
        assert (!currentMove);
        return ReturnStatus::Continue;
    }
    assert (!the_uci.pv.isFollowing());

    // stand pat
    score = eval;
    if (beta <= score) {
        bound = FailHigh;
        assert (!currentMove);
        return ReturnStatus::Continue;
    }
    if (alpha < score) {
        alpha = score;
        bound = ExactBound;
        child().beta = alpha.toBeta();
    }

    assert (child().alpha == (child().isPv() ? beta.toAlpha() : child().beta.minus1()));
    assert (child().beta == alpha.toBeta());

    if (bestMove && bestMove.canBeKiller() == CanBeKiller::No) {
        RETURN_CUTOFF (searchMove(bestMove));
    }

    // impossible to capture the king, do not even try to save time
    RETURN_CUTOFF (goodCaptures(_(Op).nonKing()));

    assert (bound.is(FailLow) || bound.is(ExactBound));
    assert (!bestMove || isPseudoLegal(bestMove));
    if (movesMade() > 0) {
        saveNode();
    }
    return ReturnStatus::Continue;
}

ReturnStatus Node::goodCaptures(PiMask victims) {
    // queen promotion moves, with and without capture
    for (Pi pi : _(My).promotables()) {
        Square from{ _(My).sq(pi) };
        for (Square to : bbMovesOf(pi) & Bb{Rank8}) { // filter out underpromotions
            if (_(Op).bbSide().has(~to) || !safeForOp(to)) { // promotion with capture (always good) or safe promotion move
                RETURN_CUTOFF (searchMove(from, to, 1_ply, CanBeKiller::No));
            }
        }
    }

    // MVV (most valuable victim) order
    for (Pi victim : victims.mostValuable()) {
        Square to{ ~_(Op).sq(victim) };

        // exclude captures with underpromotions, should be no queen promotions anymore
        PiMask attackers{ canMoveTo(to) % _(My).promotables() };
        if (!attackers) { continue; }

        // simple SEE function, checks only two cases:
        // 1) victim defended by at least one pawn
        // 2) attackers does not outnumber defenders (not precise, but effective condition)
        // then prune captures by more valuable attackers
        // the rest uncertain captures considered good enough to seek in QS
        //TODO: check for pinned attackers and defenders
        //TODO: check if bad capture makes discovered check
        //TODO: check if defending pawn is pinned and cannot recapture
        //TODO: try killer heuristics for uncertain and bad captures
        if (_(Op).bbPawnAttacks().has(~to) || !safeForMe(to)) {
            attackers &= _(My).lessOrEqualValue(_(Op).piece(victim));
        }

        // LVA (least valuable attacker) order
        for (Pi attacker : attackers.leastValuable()) {
            RETURN_CUTOFF (searchMove(_(My).sq(attacker), to, 1_ply, CanBeKiller::No));
        }
    }

    return ReturnStatus::Continue;
}

ReturnStatus Node::searchNullMove() {
    RETURN_IF_STOP (the_uci.limits.countNode());

    //TRICK: null move not counted as movesMade()
    currentMove = {};
    child().childNullMove();

    Ply R{ beta <= eval-200_cp }; // convert true to 1_ply
    return negamax( Ply{(12 + +depth + +depth/4) / 4} + R);
}

void Node::childNullMove() {
    makeNullMove(parent());
    childZHash = {};
    p_ttEntry = the_tt.prefetch<TtEntry>(z());
}

ReturnStatus Node::searchMove(Move move, Ply R) {
    RETURN_IF_STOP (the_uci.limits.countNode());

    assert (move);
    assert (isPseudoLegal(move));
    assert (isPossibleMove(move));

    Square from{ move.from() };
    Square to{ move.to() };

    clearMove(from, to);
    currentMove = move;
    child().childMove(from, to);

    return negamax(finalR(R));
}

void Node::childMove(Square from, Square to) {
    bool shouldResetZHash = makeMove(parent(), from, to, parent().childZHash, [&](Z z) {
        p_ttEntry = the_tt.prefetch<TtEntry>(z);
    });

    childZHash = ply <= 1_ply || shouldResetZHash ? ZHash{} : ZHash{ parent().zHash(), parent().z() };
    if (parent().isPv()) { the_uci.pv.clear(ply); }
}

constexpr Ply Node::finalR(Ply R) const {
    if (R <= 1_ply) { return R; }
    if (inCheck()) { return depth >= 6_ply ? 2_ply : 1_ply; } // plus check extension

    return baseR + R;
}

// counter and followup move heuristic
//TRICK: history can be updated, so restart from the begining each time
template <ContIndex::_t ContType>
ReturnStatus Node::historyMove(Move move, DeepNodeIndex DeepNode) {
    for (auto i : range<decltype(the_uci.contMoves)::BucketIndex>()) {
        auto cMove{ the_uci.contMoves.get(ContType, DeepNode, i, colorToMove(), move) };
        if (!cMove) { break; } //TRICK: insert_unique_compact() garantees no holes
        if (isPossibleMove(cMove)) {
            return searchMove(cMove);
        }
    }
    return ReturnStatus::Continue;
}

void Node::clearNode() {
    assert (hasParent());
    pvPly = parent().isPv() ? ply : parent().pvPly;
    beta = parent().alpha.toBeta();
    assert (parent().beta.toAlpha() <= beta.minus1());
    alpha = isPv() ? parent().beta.toAlpha() : beta.minus1();
    killers[0] = hasAncestor(2_ply) ? ancestor(2_ply).killers[0] : Move{};
    killers[1] = {};
}

void Node::saveNode() {
    assert (movesMade() > 0);
    assert (!bestMove || isPseudoLegal(bestMove));
    assert ((inCheck() && staticEval.isNone()) || (!inCheck() && staticEval.hasAny() /*&& staticEval == evaluate()*/));

    TtEntry{ score, bound, depth, bestMove.ttMove(), staticEval }.write(p_ttEntry, z());
}

void Node::saveHistory() {
    saveNode();

    if (!bestMove || bestMove.canBeKiller() == CanBeKiller::No) { return; }

    if (inCheck()) {
        if (hasParent()) {
            assert (parent().currentMove);
            the_uci.inCheckKillers[colorToMove()][_(My).sqKing()][checkFrom()] = bestMove;
        }
        return;
    }

    insert_unique_pos(killers, bestMove);

    if (!hasParent()) { return; } // ply-1

    auto counterMove = parent().currentMove;
    if (counterMove) {
        the_uci.contMoves.set(Counter, deepNode, colorToMove(), counterMove, bestMove);
    }

    if (!hasAncestor(2_ply)) { return; } // ply-2
    insert_unique_pos<1>(ancestor(2_ply).killers, bestMove);

    auto followupMove = ancestor(2_ply).currentMove;
    if (followupMove) {
        the_uci.contMoves.set(Followup, deepNode, colorToMove(), followupMove, bestMove);
    }
}

Square Node::checkFrom() const {
    assert (inCheck()); assert (hasParent());
    if (_(Op).checkers().isSingleton()) { return ~_(Op).sq( _(Op).checkers().pi() ); }

    // double check: select last moved piece (only if it actually delivers check!)
    auto lastMove = parent().currentMove;
    Square to{ lastMove.to() };
    if (lastMove.isSpecial()) {
        // any pawn capture or any promotion move can double check
        assert (parent()._(My).isPawn(lastMove.from()));
        // common pawn capture or en passant capture or promotion
        to = Square{ to.file(), lastMove.from().forward().rank() };

        if (lastMove.from().isOn(Rank5) && lastMove.to().isOn(Rank5)) [[unlikely]] {
            assert (_(Op).has(to));
            if (!_(Op).checkers().has(_(Op).pi(to))) [[unlikely]] {
                // en passant can create a double discovered check with two stationary sliders
                return ~_(Op).sq( _(Op).checkers().mostValuable().first() );
            }
        }
    }
    assert (_(Op).has(to) && _(Op).checkers().has(_(Op).pi(to)));
    return ~to;
}

constexpr Color Node::colorToMove() const { return the_uci.colorToMove(ply); }

// insufficient mate material
bool Node::isDrawMaterial() const {
    auto my = _(My).material();
    auto op = _(Op).material();

    if (my.hasMatingPieces() || op.hasMatingPieces()) { return false; }

    auto myBishops = my.count(Bishop);
    auto opBishops = op.count(Bishop);

    // here both sides can have only minors pieces
    auto myMinors = my.count(Knight) + myBishops;
    auto opMinors = op.count(Knight) + opBishops;

    if (myMinors >= 2 || opMinors >= 2) { return false; }

    // lone minor cannot mate
    if (myMinors <= 1 && opMinors <= 1) { return true; }

    // myMinors:opMinors == 2:1 | 1:2 | 2:0 | 0:2
    if (myMinors == 2) {
        if (myBishops == 0) { return true; }
        if (myBishops == 1 && opMinors == 1) { return true; }
        if (myBishops == 2 && opBishops == 1) { return true; }
    } else {
        assert (opMinors == 2);
        if (opBishops == 0) { return true; }
        if (opBishops == 1 && myMinors == 1) { return true; }
        if (opBishops == 2 && myBishops == 1) { return true; }
    }

    return false;
}

bool Node::isRepetition() const {
    if (rule50() < 4_ply) { return false; }

    Z z{ this->z() };

    if (ply > 4_ply) {
        // search tree repetitions (2-fold is draw); ply and ply-2 cannot be chess position repetitions
        auto* next = &ancestor(2_ply);
        while (next->zHash().has(z)) {
            next = &next->ancestor(2_ply);
            assert (next);
            if (next->z() == z) { return true; }
        }
        assert (next->ply.hasAny());
    }

    // game history repetitions
    return rule50() >= ply && (isPv()
        ? the_uci.repetitions().has3(colorToMove(), z)
        : the_uci.repetitions().has2(colorToMove(), z)
    );
}

void Node::setPosition(const PositionMoves& pos) {
    assert(isRoot());
    static_cast<PositionMoves&>(*this) = pos;
    the_uci.rootBestMoves = {};

    auto& pv = the_uci.pv;
    pv.newGame();

    auto [ttEntry, p, ttHit] = TtEntry::probe(the_tt.addr<TtEntry>(z()), z());
    if (!ttHit) { return; }

    auto ttMove{ ttEntry.ttMove() };
    if (!ttMove) { return; }
    if (!isPossibleMove(ttMove.from(), ttMove.to())) [[unlikely]] { return; }

    pv.newGame(toMove(ttMove), ttEntry.bound().is(ExactBound) ? ttEntry.score() : Score{});
}

void Node::searchRoot() {
    assert(isRoot());
    killers = {};

    for (depth = 1_ply; depth.isOk(); ++depth) {
        p_ttEntry = the_tt.prefetch<TtEntry>(z());
        alpha = MatedLoss;
        beta = PlusInfinity;

        the_uci.pv.newIteration();
        auto status = search();
        if (status == ReturnStatus::Stop) { return; } // aborted search
        the_uci.pv.set(depth); // iteration fully completed

        if (status == ReturnStatus::Cutoff) { return; }
        if (the_uci.limits.iterationDeadlineReached() == ReturnStatus::Stop) { return; }
        if (depth >= the_uci.limits.maxDepth()) { return; }

        the_uci.info_pv();
        setMoves(the_uci.rootMoves()); // refresh moves for next iteration
        the_ttMeta.nextAge();
    }
}
