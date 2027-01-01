#pragma once
#include <array>
#include <cstdint>
#include <functional>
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

// Reserves a team can have, and lineup spots plus reserves.
const int kBench = 4, kRoster = 9 + kBench;
// Error ratio of a fielder at a position he hardly ever played that season.
const double kOutOfPosition = 2.5;

struct Team {
    std::string name;
    std::vector<Player> batters;   // exactly nine, in order
    std::vector<Player> pitchers;  // starter first, then relievers in order
    std::vector<std::string> positions;  // one per batter, empty if unknown
    std::vector<Player> bench;  // up to kBench batters, used only by a manager
    // Share of errors that come from each lineup spot's position, and the error
    // ratio there of each batter and then each reserve. Empty if unknown.
    std::array<double, 9> errorShare{};
    std::vector<std::array<double, 9>> gloves;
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
enum PlayKind { STEAL = NUM_EVENTS, CAUGHT, WILD_PITCH, ERROR, DOUBLE_PLAY,
                SACRIFICE,         // a bunt: batter out, runners up one
                FORCED,            // a bunt that costs the lead runner instead
                INTENTIONAL_WALK,
                // A reserve comes in: `player` is the lineup spot he takes.
                PINCH_HIT, PINCH_RUN,
                NEW_FIELDER };     // for the team in the field
struct Play {
    int kind, inning, side;  // side 0 is the away team batting
    int player;              // lineup index of the batter, or of the base stealer
    int pitcher;             // index into the staff; one past the end is the bullpen
    std::array<int, 3> bases;  // who is on base afterwards, -1 if empty
    int outs;                  // afterwards
    int runs[2];               // afterwards
    std::string pitches;       // see Pitches.h; empty if no batter was up
    int moment;                // the Moment it came from
    bool bunt;
    int reserve;               // index into the bench if he is coming in, else -1
};

// The state of the game whenever a manager could step in.
struct Moment {
    int index, inning, side;   // side 0 is the away team batting
    int batter, pitcher;       // as in Play
    int faced;                 // batters this pitcher has already faced
    std::array<int, 3> bases;
    int outs;
    int runs[2];
};

// What a manager can say. Calls that make no sense at the time are ignored.
struct Call {
    enum What {
        PLAY_ON,
        STEAL_BASE,      // arg: 0 for the runner on first, 1 for the one on second
        BUNT,            // needs a runner and fewer than two outs
        WALK_HIM,
        NEW_PITCHER,     // arg: index into the staff; nobody comes back
        HAND_OVER,       // the simulation manages from here
        // Whoever is replaced is out of the game, and no reserve comes in twice.
        PINCH_HITTER,    // arg: index into the bench
        PINCH_RUNNER,    // arg: base (0 is first) * kBench + index into the bench
        FIELDER          // arg: lineup spot * kBench + index into the bench
    } what = PLAY_ON;
    int arg = 0;
};

// Runs one or both teams by hand. They never steal or make changes unless told
// to, and a pitcher kept in past his usual number of batters gets tired.
struct Manager {
    int sides = 0;  // 1 for the away team, 2 for the home team, 3 for both
    std::function<Call(const Moment&)> decide;
};

// Chance that `runner` makes it when sent, from first (0) or from second (1).
double stealChance(const Player& runner, int from);

// Batters a pitcher faces before he leaves, or starts to tire.
int battersPerGame(const Player& pitcher);

class Matchup {
public:
    Matchup(const Team& away, const Team& home);
    // Plays one game; with `log` set, prints play-by-play and a box score,
    // and with `plays` set, records every play. Pitches are filled in only if
    // `pitches` is set, and use only its numbers, so they never change a game.
    GameResult play(Rng& rng, std::ostream* log = nullptr, std::vector<Play>* plays = nullptr,
                    Rng* pitches = nullptr, const Manager* manager = nullptr) const;

private:
    const Team* teams_[2];
    // tables_[side][pitcher][batter]: `side` bats against the other's staff.
    // Batters are followed by reserves.
    std::vector<std::array<EventTable, kRoster>> tables_[2];
    const Player& pitcherFor(int side, int index) const;
    const Player& batterFor(int side, int index) const;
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
