#pragma once
#include <array>
#include <cstdint>
#include <iosfwd>
#include <string>
#include <vector>

#include "Rng.h"
#include "Stats.h"

// Outcome probabilities for one batter against one pitcher. `park` multiplies
// hits and homers.
Rates matchup(const Player& batter, const Player& pitcher, double park = 1);

// A matchup compiled to 32-bit cumulative thresholds, so that one plate
// appearance costs one random number and a few integer compares.
class EventTable {
public:
    EventTable() = default;
    explicit EventTable(const Rates& rates);
    Event roll(Rng& rng) const {
        const uint32_t r = rng.next32();
        int e = 0;
        while (e < NUM_EVENTS - 1 && r >= upper_[e]) ++e;
        return static_cast<Event>(e);
    }

private:
    std::array<uint32_t, NUM_EVENTS - 1> upper_{};
};

// Runs an event is worth compared with an average plate appearance, seen from
// the batter's side. Duels are won on the total.
double eventRuns(Event e);

// What happens when `p` takes his turn in a duel with `rival`: a batter and a
// pitcher face each other, two of a kind each face league-average opposition.
Rates duelRates(const Player& p, const Player& rival);
EventTable duelTable(const Player& p, const Player& rival);

struct DuelResult {
    uint64_t wins[2] = {0, 0};
    uint64_t ties = 0;
    // Everything that happened: [0] is player A's plate appearances. For
    // batter vs pitcher both players share [0].
    std::array<uint64_t, NUM_EVENTS> events[2] = {};
    bool direct = false;  // batter vs pitcher, facing each other
};

// Runs per game this player is worth compared with an average one in his role:
// a full game at bat, or his usual number of batters faced.
double runsPerGame(const Player& p);

// Runs `sims` duels of `pa` plate appearances each. A batter and a pitcher face
// each other; two of a kind each face league-average opposition.
DuelResult duel(const Player& a, const Player& b, uint64_t sims, int pa, uint64_t seed);

struct Team {
    std::string name;
    std::vector<Player> batters;   // exactly nine, in order
    std::vector<Player> pitchers;  // starter first, then relievers in order
    std::vector<std::string> positions;  // one per batter, empty if unknown
    double errors = 1;  // how error-prone the fielders are, 1 = average
    double park = 1;    // effect of the home park on hits, 1 = neutral
};

// "teams/file.txt" or a team and season such as "NYY 2024".
Team loadTeam(const Database& db, const std::string& spec);
Team parseTeam(const Database& db, std::istream& in, const std::string& source);

struct GameResult {
    int runs[2] = {0, 0};  // away, home
    int innings = 0;
};

// One moment of a game, for front ends that draw it. `kind` is an Event or one
// of these extras.
enum PlayKind { STEAL = NUM_EVENTS, CAUGHT, WILD_PITCH, ERROR, DOUBLE_PLAY };
struct Play {
    int kind, inning, side;  // side 0 is the away team batting
    int player;              // lineup index of the batter, or of the base stealer
    int pitcher;             // index into the staff; one past the end is the bullpen
    std::array<int, 3> bases;  // who is on base afterwards, -1 if empty
    int outs;                  // afterwards
    int runs[2];               // afterwards
    std::string pitches;       // see Pitches.h; empty if no batter was up
};

class Matchup {
public:
    Matchup(const Team& away, const Team& home);
    // Plays one game; with `log` set, prints play-by-play and a box score,
    // and with `plays` set, records every play. Pitches are filled in only if
    // `pitches` is set, and use only its numbers, so they never change a game.
    GameResult play(Rng& rng, std::ostream* log = nullptr, std::vector<Play>* plays = nullptr,
                    Rng* pitches = nullptr) const;

private:
    const Team* teams_[2];
    // tables_[side][pitcher][batter]: `side` bats against the other's staff.
    std::vector<std::array<EventTable, 9>> tables_[2];
    const Player& pitcherFor(int side, int index) const;
    const Player bullpen_ = averagePlayer(Kind::Pitcher, "the bullpen");
    std::vector<int> limits_[2];  // batters each pitcher faces before leaving
};

struct GamesResult {
    uint64_t games = 0;
    uint64_t wins[2] = {0, 0};
    uint64_t runs[2] = {0, 0};
    uint64_t extras = 0, shutouts = 0;
    std::vector<uint64_t> scores;  // [away * 32 + home], runs capped at 31
};

GamesResult simulateGames(const Team& away, const Team& home, uint64_t games, uint64_t seed);
