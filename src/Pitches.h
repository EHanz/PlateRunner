#pragma once
#include <array>
#include <string>

#include "Rng.h"
#include "Stats.h"

// Numbers for the pitches of a game or duel, apart from those that decide it.
inline Rng pitchRng(uint64_t seed) { return Rng(~seed); }

// Fills in the pitches of a plate appearance whose result is already known, so
// that showing them changes neither the result nor anybody's odds.
//
// Pitches are letters, as in Retrosheet's records: B ball, C called strike,
// S swinging strike, F foul, X in play, H hit batter.
class PitchModel {
public:
    // `rates` are the outcome chances of this batter against this pitcher.
    explicit PitchModel(const Rates& rates);

    // A pitch sequence that ends in `result`, as likely as the count-by-count
    // model says it is among all sequences that do.
    std::string draw(Event result, Rng& rng) const;

    // Chance that the model ends in a strikeout, a walk or anything else.
    double chanceOf(Event result) const;

private:
    enum Pitch { BALL, CALLED, SWINGING, FOUL, IN_PLAY, HIT, NUM_PITCHES };
    enum Ending { STRIKEOUT, WALK, HIT_BATTER, CONTACT, NUM_ENDINGS };
    static Ending endingOf(Event e);
    void solve();  // works out reach_ from pitch_

    // By balls and strikes: how often each pitch happens, and the chance of
    // each ending from there.
    std::array<std::array<std::array<double, NUM_PITCHES>, 3>, 4> pitch_{};
    std::array<std::array<std::array<double, NUM_ENDINGS>, 3>, 4> reach_{};
};
