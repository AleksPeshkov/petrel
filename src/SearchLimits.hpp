#ifndef SEARCH_LIMITS_HPP
#define SEARCH_LIMITS_HPP

#include <atomic>
#include <chrono>
#include "Score.hpp"

using namespace std::chrono_literals;

using clock_type = std::chrono::steady_clock;
using TimePoint = clock_type::time_point;
using TimeInterval = clock_type::duration;

inline TimePoint timeNow() { return clock_type::now(); }

// ::timeNow() - start
inline TimeInterval elapsedSince(TimePoint start) { return ::timeNow() - start; }

class PrincipalVariation;
class UciPosition;

struct UciLimits {
    static constexpr TimeInterval MoveOverheadDefault{1500us};

    array<TimeInterval, Color> time{}; // go wtime|btime
    array<TimeInterval, Color> inc{}; // go winc|binc
    TimeInterval movetime{}; // go movetime
    TimeInterval moveOverhead{MoveOverheadDefault}; // option Move Overhead

    node_count_t nodes{NodeLimitNone}; // go nodes
    int movestogo{0}; // go movestogo
    Ply depth{Ply::last()}; // go depth

    bool ponder{false}; // go ponder
    bool infinite{false}; // go infinite
    bool canPonder{false}; // option Ponder
    bool isNewGame{false}; // set by Uci::newGame(), reset by Uci::go()

    void readGo(istream&); // defined in Uci.cpp
};

class SearchLimits {
    // thinking time pool scaled to OptimumTimeQuota = 100% of averageMoveTime()
    enum time_quota_enum { IterationQuota = 13, OptimumTimeQuota = 20, MaxQuota = 64 };

    // NormalMove time = 100% of averageMoveTime(), EasyMove = 3/5, HardMove = 8/5 (Fibonacci numbers)
    enum time_strategy_enum { ExactTime = 0, EasyMove = 3, NormalMove = 5, HardMove = 8 };

    static constexpr TimeInterval UnlimitedTime{TimeInterval::max()};
    static constexpr int LookAheadMoves{16}; // number of moves to allocate time for
    static constexpr node_count_t QuotaLimit{1000}; // default quotaLimit_ value
    static constexpr node_count_t QuotaLimitSmall{100}; // quotaLimit_ value for QuotaSmallTime
    static constexpr TimeInterval QuotaSmallTime{1ms}; // time interval value for QuotaLimitSmall

    node_count_t nodes_{0}; // (0 <= nodes_ && nodes_ <= nodesLimit_)
    node_count_t nodesLimit_{NodeLimitNone}; // `go nodes` limit
    mutable node_count_t quotaLimit_{QuotaLimit}; // number of searched nodes to check time deadline

    // number of remaining nodes before (slow) checking for time deadline and UCI stop
    // (0 <= quotaCounter_ && quotaCounter_ <= quotaLimit_)
    int quotaCounter_{0};

    Ply maxDepth_{Ply::last()}; // go depth

    // set by 'stop' UCI command, read by search
    std::atomic_bool stop_{false};

    // 'go ponder' mode, reset by 'stop' or 'ponderhit' UCI command, read by both search and input
    std::atomic_bool pondering_{false};

    TimePoint searchStartTime_{}; // reset in newSearch()
    TimeInterval timePool_{UnlimitedTime}; // maximum move thinking time

// dynamic time management:

    // root position low material iteration time bonus: 0 | +10% | +20% | +30%
    // less pieces remain, the better BF, the less time to finish iteration needed in average
    int lowMaterialQuotaBonus_{0};

    time_strategy_enum timeStrategy_{ExactTime}; // ExactTime = 0, EasyMove = 3, NormalMove = 5, HardMove = 8
    Move  lastMove_; // last best root move (for updating timeStrategy_)
    Score lastScore_; // last best root move score (for updating timeStrategy_)
    Ply hardMoveDepth_; // iteration when HardMove triggered

private:
    template <time_quota_enum TimeQuota>
    [[nodiscard]] ReturnStatus reachedTime() const;

    void assertNodesOk() const;
    ReturnStatus refreshQuota();

public:
    constexpr Ply maxDepth() const { return maxDepth_; }
    constexpr node_count_t getNodes() const { return nodes_ - quotaCounter_; } // exact number of searched nodes

// called from the Uci input handling thread:
    TimePoint newSearch(); // clear search state
    bool setLimits(const UciLimits&, const UciPosition&); // return false if search should not start
    void stop();
    void ponderhit();

    bool pondering() const { return pondering_.load(std::memory_order_relaxed); }
    auto searchStartTime() const { return searchStartTime_; }

// used in search.cpp:
    // checks for search stop reasons
    [[nodiscard]] ReturnStatus countNode() {
        assertNodesOk();

        if (quotaCounter_ <= 0) {
            RETURN_IF_STOP (refreshQuota());
        }

        assert (quotaCounter_ > 0);
        --quotaCounter_;

        assertNodesOk();
        return ReturnStatus::Continue;
    }

    [[nodiscard]] ReturnStatus lastDeadlineReached() const;
    [[nodiscard]] ReturnStatus iterationDeadlineReached() const;
    [[nodiscard]] ReturnStatus updateTimeStrategy(const PrincipalVariation&);
};

#endif
