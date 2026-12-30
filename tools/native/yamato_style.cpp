#include "yamato_style.h"
#include <algorithm>
#include <cmath>

namespace YamatoStyle {
constexpr double kIdleReset = 15.;
int64_t reward(int64_t red, int rank) {
    if (red <= 0 || rank < 1 || rank > 7) return red;
    // Integer half-up rounding, after the normal enemy and NG+ calculation.
    const int p = percent[rank];
    const int64_t tail = ((red % 100) * p + 50) / 100;
    if (red / 100 > (INT64_MAX - tail) / p) return INT64_MAX;
    return (red / 100) * p + tail;
}

int Meter::rank() const {
    int r = 0;
    while (r < 7 && points >= thresholds[r+1]) ++r;
    return r;
}

View Meter::view() const {
    const int r = rank();
    const float fill = r == 7 ? 1.f :
        float(points - thresholds[r]) / (thresholds[r+1] - thresholds[r]);
    return {r, fill, float(flash / .36), points ? float(std::min(1., kIdleReset - idle)) : 0.f};
}

Cast Meter::begin(MoveDef def) {
    ++serial;
    actions[serial % actions.size()] = Action{serial, def};
    return serial;
}

void Meter::reset() {
    retired = serial;
    used = points = chainDepth = pendingPromotion = 0;
    idle = flash = drain = 0;
}

int Meter::takePromotion() {
    const int p = pendingPromotion;
    pendingPromotion = 0;
    return p;
}

void Meter::add(int delta, int limit) {
    if (delta <= 0) return;
    const int before = rank();
    if (points < limit) points += std::min(delta, limit - points);
    idle = drain = 0;
    const int after = rank();
    if (after > before) {
        flash = .36;
        pendingPromotion = std::max(pendingPromotion, after);
    }
}

// All victims of one attack share the rank before its first contact.
// This keeps delayed kills and synchronous damage callbacks in agreement.
int Meter::rewardRank(Cast id) {
    auto& a = actions[id % actions.size()];
    if (id <= retired || a.id != id) return 0;
    if (a.initialRank < 0) a.initialRank = rank();
    return a.initialRank;
}

// The combat attribution table already deduplicates deaths across callbacks.
void Meter::confirmedKill(Cast id) {
    const auto& a = actions[id % actions.size()];
    if (id <= retired || a.id != id || a.def.id != Move::End) return;
    add(50, INT32_MAX); // Keep surplus SSS points even beyond the normal meter cap.
}

void Meter::hit(Cast id, uintptr_t target) {
    auto& a = actions[id % actions.size()];
    if (!target || id <= retired || a.id != id || a.def.points <= 0 || a.count >= int(a.targets.size())) return;
    if (a.def.id == Move::End && a.count) return; // Only kills earn extra points.
    for (int i=0; i<a.count; ++i) if (a.targets[i]==target) return;
    a.targets[a.count++] = target;
    if (a.count > 1) {
        add(a.gain / 20); // At most two extra targets (+10%), never per pulse.
        return;
    }
    const auto& d = a.def;
    int repeats = 0;
    for (int i=0; i<used; ++i) if (history[i].id == d.id) ++repeats;
    constexpr int normalWeight[]    = {100, 40, 15, 0};
    constexpr int precisionWeight[] = {100, 65, 35, 10};
    const int idx = std::min(3, repeats);
    const int scale = d.precision ? precisionWeight[idx] : normalWeight[idx];
    int bonus = 0;
    int depth = d.chain && d.stage == 1 ? 1 : 0;
    if (used && idle <= 3.) {
        // Assist shots count for variety but cannot interrupt a sword combo.
        int i = 0;
        if (d.family != Family::Mirage)
            while (i < used && history[i].family == Family::Mirage) ++i;
        if (i < used) {
            const auto& prev = history[i];
            if (prev.family != d.family) bonus += 20;
            if (prev.air != d.air && prev.family != Family::Mirage && d.family != Family::Mirage)
                bonus += 30;
            const bool chain = d.chain && prev.chain == d.chain && chainDepth == prev.stage &&
                               chainDepth > 0 && d.stage == prev.stage+1;
            if (chain) depth = d.stage;
            if (d.finisher && (chain || (d.precision && prev.precision))) bonus += 25;
        }
    }
    if (d.family != Family::Mirage) chainDepth = depth;
    used = std::min(used+1, int(history.size()));
    for (int i=used-1; i>0; --i) history[i] = history[i-1];
    history[0] = d;
    a.gain = (d.points * scale * (100 + std::min(60,bonus)) + 5000) / 10000;
    add(a.gain);
}

void Meter::sheath(Cast id) {
    auto& a = actions[id % actions.size()];
    if (id <= retired || a.id != id || a.sheathed || !a.gain) return;
    a.sheathed = true;
    add(std::min(30, a.gain / 2));
}

void Meter::hurt() {
    chainDepth = 0;
    const int r = rank();
    points = thresholds[std::max(0,r-2)];
    flash = 0;
    pendingPromotion = 0;
    // Taking damage must not retire an attack still in flight.
    if (!points) {
        used = 0;
        idle = drain = 0;
    }
}

void Meter::tick(double seconds) {
    if (seconds <= 0 || !used) return;
    flash = std::max(0., flash - seconds);
    constexpr double graceByRank[8] = {4., 4., 4., 3.5, 3.5, 2.5, 2.5, 2.};
    constexpr double rateByRank[8]  = {40., 45., 55., 65., 85., 115., 155., 200.};
    double rem = seconds;
    while (rem > 0 && used) {
        const double step = std::min(rem, 0.05);
        rem -= step;
        idle += step;
        if (idle >= kIdleReset - 1e-9) { reset(); return; }
        const int r = rank();
        const double g = graceByRank[r];
        if (idle > g) {
            const double active = std::min(step, idle - g);
            drain += active * rateByRank[r];
            const int drop = int(drain);
            if (drop > 0) {
                points = std::max(0, points - drop);
                drain -= drop;
            }
        }
    }
}
}
