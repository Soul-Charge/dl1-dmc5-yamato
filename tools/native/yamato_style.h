#pragma once
#include "yamato_style_moves.h"
#include <array>

namespace YamatoStyle {
using Cast = uint64_t;
struct View {
    int rank = 0;
    float fill = 0, flash = 0, alpha = 0;
};
inline constexpr int thresholds[] = {0, 100, 280, 540, 900, 1400, 2100, 3000};
inline constexpr int kMaxPoints = 3400;
inline constexpr int percent[] = {100,105,110,120,130,150,175,200};
int64_t reward(int64_t red, int rank);

// Game-thread state. Delayed pulses and all projectiles of one formation
// carry the same serial. Expired serials never evict newer ones on impact.
class Meter {
public:
    Cast begin(Move id) {
        return unsigned(id) < unsigned(Move::Count) ? begin(moves[unsigned(id)]) : 0;
    }
    Cast begin(MoveDef def);
    void hit(Cast id, uintptr_t target);
    int rewardRank(Cast id);
    void confirmedKill(Cast id);
    void sheath(Cast id);
    void hurt();
    void tick(double seconds);
    void reset();
    int score() const { return points; }
    int rank() const;
    int takePromotion();
    View view() const;
private:
    struct Action {
        Cast id = 0;
        MoveDef def{};
        std::array<uintptr_t, 3> targets{};
        int count = 0, gain = 0, initialRank = -1;
        bool sheathed = false;
    };
    std::array<Action, 256> actions{};
    std::array<MoveDef, 8> history{};
    int used = 0, points = 0;
    int chainDepth = 0;
    int pendingPromotion = 0;
    Cast serial = 0, retired = 0;
    double idle = 0, flash = 0, drain = 0;
    void add(int delta, int limit = kMaxPoints);
};
}
