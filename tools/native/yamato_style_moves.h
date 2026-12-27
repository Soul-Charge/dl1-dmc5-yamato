#pragma once
#include <cstdint>

namespace YamatoStyle {
enum class Family : uint8_t { Blade, Dash, Dimension, Precision, Mirage, Ultimate, Launcher, Aerial };
enum class Move : uint16_t {
    Iai, AirIai, Rapid, Cut, AirCut, Perfect, AirPerfect, FinalCut, AirFinal,
    Shot, Spiral, Blister, Storm, Rain, End, Count
};

// One entry per independently scored action. Combo stages use distinct ids,
// a common nonzero chain and consecutive stages starting at 1.
struct MoveDef {
    Move id;
    Family family;
    int points;
    bool air = false;
    bool precision = false;
    bool finisher = false;
    uint16_t chain = 0;
    uint8_t stage = 0;
};
inline constexpr MoveDef moves[] = {
    {Move::Iai, Family::Blade, 40},
    {Move::AirIai, Family::Blade, 40, true},
    {Move::Rapid, Family::Dash, 80},
    {Move::Cut, Family::Dimension, 70},
    {Move::AirCut, Family::Dimension, 90, true},
    {Move::Perfect, Family::Precision, 130, false, true},
    {Move::AirPerfect, Family::Precision, 130, true, true},
    {Move::FinalCut, Family::Precision, 200, false, true, true},
    {Move::AirFinal, Family::Precision, 200, true, true, true},
    {Move::Shot, Family::Mirage, 20},
    {Move::Spiral, Family::Mirage, 20},
    {Move::Blister, Family::Mirage, 20},
    {Move::Storm, Family::Mirage, 20},
    {Move::Rain, Family::Mirage, 20},
    {Move::End, Family::Ultimate, 250}
};
constexpr bool validRegistry() {
    if (sizeof(moves)/sizeof(*moves) != unsigned(Move::Count)) return false;
    for (unsigned i=0; i<unsigned(Move::Count); ++i)
        if (unsigned(moves[i].id)!=i || moves[i].points<=0) return false;
    return true;
}
static_assert(validRegistry(), "Each move needs one definition in enum order");
}
