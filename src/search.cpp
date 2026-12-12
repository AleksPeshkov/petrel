#include "search.hpp"
#include "Uci.hpp"
#include "Position_impl.hpp"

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
    if (remainingTime < 1ms) { quotaLimit_ = QuotaLimitSmall; }
    return remainingTime > 0ms ? ReturnStatus::Continue : ReturnStatus::Stop;
}
ReturnStatus SearchLimits::lastDeadlineReached() const { return reachedTime<MaxQuota>(); }
ReturnStatus SearchLimits::iterationDeadlineReached() const { return reachedTime<IterationQuota>(); }

ReturnStatus SearchLimits::updateTimeStrategy(const PrincipalVariation& pv) {
    if (timeStrategy_ == ExactTime) { return ReturnStatus::Continue; }

    auto bestMove = pv.getMove(0_ply);
    auto score = pv.score();
    auto depth = pv.depth();

    if (lastMove_.isNone()) {
        lastMove_ = bestMove;
    } else {
        if (lastMove_ != bestMove) {
            lastMove_ = bestMove;
            timeStrategy_ = HardMove; // best root move just have changed
            hardMoveDepth_ = depth;
        } else if (lastScore_.isEval() && score.isEval() && Eval{score} + 40_cp <= Eval{lastScore_}) {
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

void Node::clearNode() {
    assert (hasParent());
    pvPly = parent().isPv() ? ply : parent().pvPly;
    alpha = -parent().beta;
    beta = -parent().alpha;
    killers[0] = hasAncestor(2_ply) ? ancestor(2_ply).killers[0] : Move{};
    killers[1] = {};
}

void Node::assertOk() const {
    assert (alpha < beta);
    assert (!the_uci.pv.isFollowing() || isPv());
    if (score.isAny()) {
        assert (score < beta || bound.is(FailHigh));
        assert (alpha <= score || bound.is(FailLow));
    }
    assert (Score{MateLoss} <= alpha);
    assert (beta <= Score{MateWin});
}

ReturnStatus Node::negamax(Ply R) {
    child().depth = depth - R; //TRICK: Ply >= 0
    /* assert (child().depth >= 0); */
    child().generateMoves();
    RETURN_IF_STOP (child().search());
    assert (!the_uci.pv.isFollowing());
    assertOk();

    auto childScore = -child().score;

    if (childScore <= alpha) {
        if (score.isNone() || score < childScore) {
            score = childScore;
        }
    } else {
        // do not use R param as actual reduction can differ
        auto childR = child().currentR();

        // full depth research (unless it was a null move search or final position)
        if (currentMove.isAny() && childR >= 2_ply) {
            if (child().isPv()) {
                // rare case (the first move from PV with reduced depth)
                child().alpha = -beta;
                assert (child().beta == -alpha);
            } else {
                assert (child().alpha == child().beta.minus1());
            }
            return negamax();
        }

        if (beta <= childScore) {
            score = childScore;
            bound = FailHigh;
            // currentMove.isNone() after NMP
            if (currentMove.isAny()) {
                bestMove = currentMove;
                saveHistory();
            }
            return ReturnStatus::Cutoff;
        }

        assert (childR <= 1_ply);
        assert (alpha < childScore && childScore < beta);
        assert (isPv()); // alpha < childScore < beta, so current window cannot be zero
        assert (currentMove.isAny()); // null move in PV is not allowed

        if (!child().isPv()) {
            child().pvPly = child().ply;
            assert (child().isPv());
            child().alpha = -beta;
            assert (child().beta == -alpha);
            // Principal Variation Search (PVS) research with full window and full depth
            return negamax();
        }

        score = childScore;
        bound = ExactBound;
        assert (currentMove.isAny()); // null move in PV is not allowed
        bestMove = currentMove;

        the_uci.pv.set(ply, bestMove);

        if (isRoot()) {
            the_uci.pv.set(depth-1_ply); // unfinished iteration, so report depth-1
            the_uci.pv.set(score);

            RETURN_IF_STOP (the_uci.limits.updateTimeStrategy(the_uci.pv));

            if (depth > 1_ply) { the_uci.info_pv(); }
        }

        alpha = score;
        child().beta = -alpha;
    }

    // set zero window for the next sibling move search
    child().alpha = child().beta.minus1(); // can be either 1 centipawn or 1 mate distance ply
    child().pvPly = pvPly;

    assert (child().beta == -alpha);
    return ReturnStatus::Continue;
}

ReturnStatus Node::search() {
    deepNode = {depth > ply ? DeepNode : ShallowNode};
    baseR = Ply{+depth / 8};
    eval  = {};
    cEval = {};
    score = {};
    bound = FailLow;
    currentMove = {};
    bestMove = {};
    assertOk();

    if (!isRoot()) {
        if (inCheck()) {
            if (movesTotal() == 0) {
                // checkmate
                score = Score::mateLoss(ply);
                assert (currentMove.isNone());
                return ReturnStatus::Continue;
            } else if (depth <= 3_ply && movesTotal() == 1) {
                // single reply extension
                depth += 1_ply;
            }

            // check extension
            depth += 1_ply;
        } else {
            if (movesTotal() == 0) {
                // stalemate
                assert (!inCheck());
                score = Score{DrawScore};
                assert (currentMove.isNone());
                return ReturnStatus::Continue;
            }
        }

        if (isRepetition() || rule50().isDraw() || isDrawMaterial()) {
            score = Score{DrawScore};
            assert (currentMove.isNone());
            return ReturnStatus::Continue;
        }

        // mate-distance pruning
        alpha = std::max(alpha, Score::mateLoss(ply));
        if (!(alpha < std::min(beta, Score::mateWin(ply + 1_ply)))) {
            score = alpha;
            assert (currentMove.isNone());
            return ReturnStatus::Continue;
        }
    }

    // lookup Transposition Table
    do {
        assert (eval.isNone());
        assert (cEval.isNone());
        assert (score.isNone());
        assert (bestMove.isNone());

        auto [ttEntry, p, ttHit] = TtEntry::probe(p_ttEntry, z());
        p_ttEntry = p; // pointer where to write current node

        if (the_uci.pv.isFollowing()) {
            bestMove = the_uci.pv.followMove(ply);
            assert (isPv());
            assert (isPossibleMove(bestMove));
            assert (isRoot() || parent().currentMove == the_uci.pv.getMove(parent().ply));

            // refresh TT in case it have been overwritten
            if (!inCheck()) { cEval = eval = evaluate(); }
            TtEntry{ eval, the_uci.pv.score(ply), ply, ExactBound, depth, bestMove.ttMove() }.write(p_ttEntry, z());
            break;
        }

        if (!ttHit) {
            if (!inCheck()) { cEval = eval = evaluate(); }
            break;
        }

        auto ttMove = ttEntry.ttMove();
        if (ttMove.isNone()) {
            if (!ttEntry.bound().is(FailLow)) [[unlikely]] {
                ++the_ttMeta.collisions;
                if (!inCheck()) { cEval = eval = evaluate(); }
                break;
            }
        } else {
            if (!isPossibleMove(ttMove.from(), ttMove.to())) [[unlikely]] {
                ++the_ttMeta.collisions;
                if (!inCheck()) { cEval = eval = evaluate(); }
                break;
            }
            bestMove = toMove(ttMove);
        }

        if (!ttEntry.isOk(inCheck())) [[unlikely]] {
            ++the_ttMeta.collisions;
            bestMove = {};
            if (!inCheck()) { cEval = eval = evaluate(); }
            break;
        }

        ++the_ttMeta.hits;

        Bound ttBound = ttEntry.bound();
        Score ttScore = ttEntry.score(ply);

        if (!isPv() && depth <= ttEntry.draft() &&
            ttBound.has(beta <= ttScore ? FailHigh : FailLow) // Exact is both
        ) {
            score = ttScore;
            bound = ttBound;
            ttEntry.refresh(p_ttEntry, z());
            return ReturnStatus::Continue;
        }

        if (!inCheck()) {
            Eval ttEval = ttEntry.eval();
            if (deepNode) {
                eval = evaluate();
                if (eval != ttEval) [[unlikely]] {
                    ++the_ttMeta.collisions;
                    bestMove = {};
                    if (!inCheck()) { cEval = eval = evaluate(); }
                    break;
                }
            } else {
                eval = ttEval; // reuse saved eval
            }

            if (ttScore.isEval() && ttBound.has(eval <= Eval{ttScore} ? FailHigh : FailLow) // Exact is both
            ) {
                cEval = Eval{ttScore};
            } else {
                cEval = eval;
            }
        }
    } while(false);

    assert ((inCheck() && eval.isNone()) || (!inCheck() && eval.isAny()));
    assert (bestMove.isNone() || isPossibleMove(bestMove));

    if (ply == Ply::last()) {
        // no room to search deeper
        score = inCheck() ? alpha : Score{cEval};
        assert (currentMove.isNone());
        return ReturnStatus::Continue;
    }

// search all moves:

    // prepare empty child node to make moves into
    child().clearNode();

    if (depth <= 0_ply && !inCheck()) {
        assert (depth == 0_ply);
        return quiescence();
    }

    assert (currentMove.isNone());

    if (!isPv() && cEval.isAny()) {
        if (Score{MinEval} <= beta && beta <= Score{cEval}) {
            // Static Null Move Pruning (Reverse Futility Pruning)
            if (depth < 4_ply) {
                constexpr std::array<Eval, 4> rfpMargins{ 0_cp, 50_cp, 150_cp, 200_cp };
                if (beta <= Score{cEval - rfpMargins[+depth]}) {
                    score = Score{cEval};
                    assert (currentMove.isNone());
                    return ReturnStatus::Continue;
                }
            }

            // Null Move Pruning
            if (
                depth >= 2_ply // overhead higher then gain at very low depth
                && _(My).material().canNullMove() // avoid null move in late endgame
            ) {
                RETURN_CUTOFF (searchNullMove());
            }
        }

        if (alpha <= Score{MaxEval} && depth < 4_ply) {
            constexpr std::array<Eval, 4> fpMargins{ 0_cp, 50_cp, 250_cp, 350_cp };
            if (Score{cEval + fpMargins[+depth]} < alpha) {
                // Razoring
                return quiescence();
            }
        }
    }

    // trying TT move first
    if (bestMove.isAny()) {
        RETURN_CUTOFF (searchMove(bestMove));
    }
    assert (!the_uci.pv.isFollowing());

    if (isRoot()) {
        for (auto move : the_uci.rootBestMoves) {
            if (move.isNone()) { break; }
            RETURN_CUTOFF (searchIfPossible(move));
        }
    }

    RETURN_CUTOFF (goodCaptures(_(Op).nonKing()));

    if (inCheck()) {
        if (hasParent()) { //TODO: use game history move when root in check
            RETURN_CUTOFF (searchIfPossible(
                the_uci.killersInCheck[colorToMove()][_(My).sqKing()][parent().currentMove.to()]
            ));
        }
    } else {
        RETURN_CUTOFF (searchIfPossible(killers[0]));

        auto counterMove = hasParent() ? parent().currentMove : Move{}; //TODO: use game history move
        if (counterMove.isAny()) {
            RETURN_CUTOFF (contMove(Counter, counterMove)); // ply-1
        }

        auto followupMove = hasAncestor(2_ply) ? ancestor(2_ply).currentMove : Move{}; //TODO: use game history move
        if (followupMove.isAny()) {
            RETURN_CUTOFF (contMove(Followup, followupMove)); // ply-2
        }

        RETURN_CUTOFF (searchIfPossible(killers[1]));

        if (counterMove.isAny()) {
            RETURN_CUTOFF (contMove(Counter, counterMove)); // ply-1
        }
        if (followupMove.isAny()) {
            RETURN_CUTOFF (contMove(Followup, followupMove)); // ply-2
        }
    }

    do {
        // going to search only non-captures, mask out remaining unsafe captures to avoid redundant safety checks
        //TRICK: ~ is not a negate bitwise operation but byteswap -- flip opponent's bitboard
        //TODO: mask out pinned enemy pawns
        const Bb bbAvoid{ ~(_(Op).bbPawnAttacks() | _(Op).bbSide()) };
        PiMask safePieces = {}; // pieces on safe squares

        // officers (Q, R, B/N order) moves from unsafe to safe squares
        for (Pi pi : _(My).officers().mostValuableFirst()) {
            Square from{ _(My).sq(pi) };

            if (!bbAttacked().has(from)) {
                // piece is not attacked at all
                safePieces += PiMask{pi};
                continue;
            }

            assert (_(Op).attackersTo(~from).isAny());

            if (_(Op).attackersTo(~from).isNone(_(Op).lessOrEqualValue(_(My).piece(pi)))) {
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
        for (Pi pi : safePieces.leastValuableFirst()) {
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
        for (Pi pi : _(My).officers().leastValuableFirst()) {
            Square from{ _(My).sq(pi) };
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
        for (Pi pi : _(My).officers().leastValuableFirst()) {
            Square from{ _(My).sq(pi) };
            for (Square to : bbMovesOf(pi)) {
                RETURN_CUTOFF (searchMove(from, to, 4_ply));
            }
        }
    } while (false);

    if (movesMade() == 0) {
        // not stalemate, all moves pruned
        assert (bound.is(FailLow));
        assert (bestMove.isNone());
        assert (currentMove.isNone());
        assert (!inCheck());
        if (score.isNone()) { score = alpha; } // !score.isNone() if null move happened (null move not counted in movesMade())
        return ReturnStatus::Continue;
    }

    if (bound.is(ExactBound)) {
        assert (isPseudoLegal(bestMove));
        saveHistory();
        if (isRoot()) { ::insert_unique_compact(the_uci.rootBestMoves, bestMove); }
    } else {
        assert (bound.is(FailLow));
        assert (bestMove.isNone() || isPseudoLegal(bestMove));
        assert (depth > 0_ply);
        assert (score.isOk(ply));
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
            if ((_(Op).attackersTo(~to) & opLessValue).isAny()) {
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

    // stand pat
    score = Score{cEval};
    if (beta <= score) {
        assert (currentMove.isNone());
        the_uci.pv.stopFollowing();
        return ReturnStatus::Continue;
    }
    if (alpha < score) {
        alpha = score;
        child().beta = -alpha;
        bound = ExactBound;
    }

    assert (child().alpha == -beta);
    assert (child().beta == -alpha);

    if (bestMove.isAny() && (the_uci.pv.isFollowing() || bestMove.canBeKiller() == CanBeKiller::No)) {
        RETURN_CUTOFF (searchMove(bestMove));
    }
    assert (!the_uci.pv.isFollowing());

    // impossible to capture the king, do not even try to save time
    RETURN_CUTOFF (goodCaptures(_(Op).nonKing()));

    assert (bound.is(FailLow) || bound.is(ExactBound));
    assert (bestMove.isNone() || isPseudoLegal(bestMove));
    assert (score.isOk(ply));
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
    for (Pi victim : victims.mostValuableFirst()) {
        Square to{ ~_(Op).sq(victim) };

        // exclude captures with underpromotions, should be no queen promotions anymore
        PiMask attackers{ canMoveTo(to) % _(My).promotables() };
        if (attackers.isNone()) { continue; }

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
        for (Pi attacker : attackers.leastValuableFirst()) {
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

    return negamax(Ply{ (14 + +depth) / 4 });
}

void Node::childNullMove() {
    makeNullMove(parent());
    childZHash = {};
    p_ttEntry = the_tt.prefetch<TtEntry>(z());
}

ReturnStatus Node::searchMove(Move move, Ply R) {
    RETURN_IF_STOP (the_uci.limits.countNode());

    assert (move.isAny());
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
ReturnStatus Node::contMove(ContIndex::_t ContType, Move move) {
    for (auto i : range<decltype(the_uci.contMoves)::BucketIndex>()) {
        auto contMove{ the_uci.contMoves.get(deepNode, ContType, i, colorToMove(), move) };
        if (contMove.isNone()) { break; } //TRICK: insert_unique_compact() garantees no holes
        if (isPossibleMove(contMove)) {
            return searchMove(contMove);
        }
    }
    return ReturnStatus::Continue;
}

void Node::saveNode() {
    assert (bestMove.isNone() || isPseudoLegal(bestMove));
    assert ((inCheck() && eval.isNone()) || (!inCheck() && eval.isAny() /*&& eval == evaluate()*/));
    assert (score.isOk(ply));

    TtEntry{ eval, score, ply, bound, depth, bestMove.ttMove() }.write(p_ttEntry, z());
}

void Node::saveHistory() {
    saveNode();

    if (bestMove.isNone() || bestMove.canBeKiller() == CanBeKiller::No) { return; }

    if (inCheck()) {
        if (hasParent()) {
            assert (parent().currentMove.isAny());
            the_uci.killersInCheck[colorToMove()][_(My).sqKing()][parent().currentMove.to()] = bestMove;
        }
        return;
    }

    insert_unique_pos(killers, bestMove);

    if (!hasParent()) { return; } // ply-1

    auto counterMove = parent().currentMove;
    if (counterMove.isAny()) {
        the_uci.contMoves.set(deepNode, Counter, colorToMove(), counterMove, bestMove);
    }

    if (!hasAncestor(2_ply)) { return; } // ply-2
    insert_unique_pos<1>(ancestor(2_ply).killers, bestMove);

    auto followupMove = ancestor(2_ply).currentMove;
    if (followupMove.isAny()) {
        the_uci.contMoves.set(deepNode, Followup, colorToMove(), followupMove, bestMove);
    }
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
        while (!next->zHash().isNone(z)) {
            next = &next->ancestor(2_ply);
            assert (next);
            if (next->z() == z) { return true; }
        }
        assert (next->ply > 0_ply);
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
    pv.newSearch({});

    for (Node* node = this; ; node = &node->child()) {
        node->pvPly = node->ply; // mark as PV node so isRepetition() uses 3-fold game history

        if (!node->isRoot() && node->isRepetition()) {
            break;
        }

        auto [ttEntry, p, ttHit] = TtEntry::probe(the_tt.addr<TtEntry>(node->z()), node->z());
        if (!ttHit) { break; }

        auto ttMove = ttEntry.ttMove();
        if (ttMove.isNone()) { break; }
        if (!node->isPossibleMove(ttMove.from(), ttMove.to())) [[unlikely]] { break; }
        if (!ttEntry.isOk(node->inCheck())) [[unlikely]] { break; }

        if (node->isRoot()) {
            if (!ttEntry.bound().is(ExactBound)) {
                pv.newSearch(node->toMove(ttMove), {});
                break;
            }
            pv.newSearch(node->toMove(ttMove), ttEntry.score(0_ply));
            pv.set(ttEntry.draft());
        } else {
            if (!ttEntry.bound().is(ExactBound) || node->ply == Ply::last() || !pv.score().isOk(node->ply)) {
                break;
            }
            pv.appendRoot(node->toMove(ttMove));

            Ply draft = ttEntry.draft();
            if (draft > 0_ply) {
                if (node->inCheck()) {
                    draft -= 1_ply;
                    if (node->movesTotal() == 1 && draft <= 3_ply) {
                        draft -= 1_ply;
                    }
                }

                Ply effectiveDraft = draft + node->ply;
                if (pv.depth() > effectiveDraft) {
                    pv.set(effectiveDraft);
                }
            }
        }

        node->child().childMove(ttMove.from(), ttMove.to());
        if (node->child().rule50().isDraw()) {
            break;
        }
        node->child().generateMoves();
    }
    pv.set(std::min(pv.depth(), pv.size()));
}

ReturnStatus Node::searchRoot() {
    assert(isRoot());
    killers = {};

    this->depth = std::max(1_ply, the_uci.pv.depth());
    for (; depth <= the_uci.limits.maxDepth(); ++depth) {
        p_ttEntry = the_tt.prefetch<TtEntry>(z());
        alpha = Score{MateLoss};
        beta = Score{MateWin};
        the_uci.pv.newIteration();

        RETURN_IF_STOP (search());
        the_uci.pv.set(depth); // iteration fully completed

        RETURN_IF_STOP (the_uci.limits.iterationDeadlineReached());
        if (the_uci.limits.maxDepth() <= depth) { return ReturnStatus::Continue; }

        the_uci.info_pv();
        setMoves(the_uci.moves()); // refresh moves for next iteration
        the_ttMeta.nextAge();
    }

    return ReturnStatus::Continue;
}
