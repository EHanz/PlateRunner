#include "Pitches.h"

#include <algorithm>
#include <cmath>

namespace {

// Roughly what major-league pitches do at each count: ball, called strike,
// swinging strike, foul, in play. Rounded, from general knowledge of recent
// seasons; the constructor then bends them to fit each matchup.
const double kPitch[4][3][5] = {
    {{.395, .310, .066, .115, .110}, {.405, .120, .120, .190, .160}, {.445, .045, .140, .205, .162}},
    {{.365, .205, .088, .165, .174}, {.362, .120, .128, .208, .180}, {.385, .045, .155, .232, .180}},
    {{.350, .250, .067, .148, .182}, {.325, .140, .112, .220, .200}, {.325, .045, .150, .268, .209}},
    {{.370, .510, .010, .045, .062}, {.310, .205, .078, .192, .212}, {.285, .045, .135, .305, .227}},
};
const double kHitBatter = 0.003;  // per pitch
const char kLetter[] = "BCSFXH";

}  // namespace

PitchModel::Ending PitchModel::endingOf(Event e) {
    return e == SO ? STRIKEOUT : e == BB ? WALK : e == HBP ? HIT_BATTER : CONTACT;
}

PitchModel::PitchModel(const Rates& rates) {
    // Scale balls and missed strikes until strikeouts and walks are as common
    // as they should be for these two players.
    double balls = 1, misses = 1;
    for (int round = 0; round < 40; ++round) {
        for (int b = 0; b < 4; ++b) {
            for (int s = 0; s < 3; ++s) {
                auto& p = pitch_[b][s];
                for (int k = 0; k < 5; ++k) p[k] = kPitch[b][s][k];
                p[BALL] *= balls;
                p[CALLED] *= misses;
                p[SWINGING] *= misses;
                p[HIT] = kHitBatter;
                double total = 0;
                for (double x : p) total += x;
                for (double& x : p) x /= total;
            }
        }
        solve();
        const auto bend = [](double want, double have) { return std::sqrt(std::max(want, 1e-4) / std::max(have, 1e-6)); };
        balls = std::min(20.0, std::max(0.05, balls * bend(rates[BB], chanceOf(BB))));
        misses = std::min(20.0, std::max(0.05, misses * bend(rates[SO], chanceOf(SO))));
    }
}

void PitchModel::solve() {
    // Backwards, from full counts to empty ones.
    for (int b = 3; b >= 0; --b) {
        for (int s = 2; s >= 0; --s) {
            const auto& p = pitch_[b][s];
            for (int e = 0; e < NUM_ENDINGS; ++e) {
                const double strike = p[CALLED] + p[SWINGING];
                double chance = e == HIT_BATTER ? p[HIT] : e == CONTACT ? p[IN_PLAY] : 0;
                chance += p[BALL] * (b == 3 ? e == WALK : reach_[b + 1][s][e]);
                chance += strike * (s == 2 ? e == STRIKEOUT : reach_[b][s + 1][e]);
                if (s < 2) chance += p[FOUL] * reach_[b][s + 1][e];
                else chance /= 1 - p[FOUL];  // a foul with two strikes changes nothing
                reach_[b][s][e] = chance;
            }
        }
    }
}

double PitchModel::chanceOf(Event result) const { return reach_[0][0][endingOf(result)]; }

std::string PitchModel::draw(Event result, Rng& rng) const {
    const Ending end = endingOf(result);
    std::string out;
    for (int b = 0, s = 0;;) {
        // Each pitch is weighted by how likely the known ending is after it.
        const auto& p = pitch_[b][s];
        std::array<double, NUM_PITCHES> weight{};
        weight[BALL] = p[BALL] * (b == 3 ? end == WALK : reach_[b + 1][s][end]);
        const double afterStrike = s == 2 ? end == STRIKEOUT : reach_[b][s + 1][end];
        weight[CALLED] = p[CALLED] * afterStrike;
        weight[SWINGING] = p[SWINGING] * afterStrike;
        weight[FOUL] = p[FOUL] * reach_[b][std::min(s + 1, 2)][end];
        weight[IN_PLAY] = end == CONTACT ? p[IN_PLAY] : 0;
        weight[HIT] = end == HIT_BATTER ? p[HIT] : 0;
        double total = 0;
        for (double x : weight) total += x;
        double at = rng.uniform() * total;
        int k = 0;
        while (k < NUM_PITCHES - 1 && at >= weight[k]) at -= weight[k++];
        while (weight[k] <= 0) --k;  // rounding can only overshoot past the end
        out += kLetter[k];
        if (k == IN_PLAY || k == HIT) return out;
        if (k == BALL && ++b == 4) return out;
        if ((k == CALLED || k == SWINGING) && ++s == 3) return out;
        if (k == FOUL && s < 2) ++s;
    }
}
