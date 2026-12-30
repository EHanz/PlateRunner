#pragma once
#include <array>
#include <istream>
#include <string>
#include <vector>

// Every plate appearance ends in exactly one of these.
enum Event { OUT, SO, BB, HBP, B1, B2, B3, HR, NUM_EVENTS };
using Rates = std::array<double, NUM_EVENTS>;

// MLB 2024 totals: the neutral run environment every matchup is played in.
extern const Rates kBaseCounts;
Rates baseRates();

enum class Kind { Batter, Pitcher };

struct Player {
    std::string name, team, league, id;
    char hand = 'R';  // R, L, or S for a switch hitter
    int year = 0;      // 0 when the file name carries no year
    Kind kind = Kind::Batter;

    int games = 0, starts = 0, saves = 0;
    int pa = 0;        // plate appearances, or batters faced for a pitcher
    Rates counts{};    // for pitchers B1 holds all non-homer hits
    std::string line;  // stat line for display

    // How often each event happens relative to the player's own league
    // (1 = average), adjusted for era. This is what lets eras meet fairly.
    Rates ratio{};

    double stealAttempt = 0;  // chance of going after reaching first
    double stealSuccess = 0;

    std::string label() const;
};

// A perfectly average player, used for neutral opposition and tired bullpens.
Player averagePlayer(Kind kind, const std::string& name);

std::vector<std::string> splitCsv(const std::string& line);
std::string fold(const std::string& s);  // lower-case, accents stripped

class Database {
public:
    // Loads every .csv in dir; throws std::runtime_error if there are none.
    void loadDirectory(const std::string& dir);
    void load(std::istream& in, const std::string& source);

    const std::vector<Player>& players() const { return players_; }

    // "Aaron Judge", "judge 2024", "bat:ohtani". Throws with a helpful message
    // when nothing, or more than one person, matches.
    const Player& find(const std::string& query) const;
    const Player& find(const std::string& query, Kind kind) const;
    std::vector<const Player*> search(const std::string& query) const;

private:
    const Player& pick(const std::string& query, const Kind* kind) const;
    std::vector<Player> players_;
};
