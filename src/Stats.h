#pragma once
#include <array>
#include <functional>
#include <istream>
#include <map>
#include <set>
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
    bool wholeSeason = true;  // false if only the stars of that season are loaded

    int games = 0, starts = 0, saves = 0;
    int pa = 0;        // plate appearances, or batters faced for a pitcher
    Rates counts{};    // for pitchers B1 holds all non-homer hits
    Rates leagueRates{};  // his league that year, per plate appearance
    std::string line;  // stat line for display

    // Estimated skill: how often each event happens relative to the player's
    // own league. Blends up to three seasons and corrects for his home park.
    // (1 = average), adjusted for era. This is what lets eras meet fairly.
    Rates ratio{};

    double stealAttempt = 0;  // chance of going after reaching first
    double stealSuccess = 0;

    std::string label() const;
};

// A perfectly average player, used for neutral opposition and tired bullpens.
Player averagePlayer(Kind kind, const std::string& name);

std::vector<std::string> splitCsv(const std::string& line);
// "2TM", "3TM" or "TOT": the combined row of a player traded that season.
bool isTotalRow(const std::string& team);
std::string fold(const std::string& s);  // lower-case, accents stripped

// How much a home park changes hits and homers, from its yearly run factor
// (100 = neutral). `share` is the share of games played there.
double parkHitFactor(double bpf, double share);

// Where each named column is. Lookups by plain text make no copies.
using Columns = std::map<std::string, size_t, std::less<>>;

struct Club {
    std::string name;
    double bpf = 100;  // run factor over the club's whole season, half at home
};

class Database {
public:
    // Loads every .csv in dir; throws std::runtime_error if there are none.
    void loadDirectory(const std::string& dir);
    void load(std::istream& in, const std::string& source);

    const std::vector<Player>& players() const { return players_; }

    // Places in players() of everyone from one year.
    const std::vector<size_t>& season(int year) const;

    // Never fails: an unknown club is named by its code and has a neutral park.
    Club club(const std::string& code, int year) const;

    // Games at a position ("C", "1B", "2B", "3B", "SS", "OF") that season, for
    // one club or, with an empty code, for all of them.
    int gamesAt(const Player& p, const std::string& position, const std::string& code = "") const;
    bool hasFielding(int year) const { return fieldingYears_.count(year) > 0; }

    // Errors at a position relative to the league, 1 = average.
    double errorRatio(const Player& p, const std::string& position) const;
    // Share of a season's errors made at a position; the six add up to 1.
    double errorShare(int year, const std::string& position) const;

    // "Aaron Judge", "judge 2024", "bat:ohtani", or an exact player id such as
    // "id:judgeaa01 2024", which tells apart players who share a name. Throws with a helpful message
    // when nothing, or more than one person, matches.
    const Player& find(const std::string& query) const;
    const Player& find(const std::string& query, Kind kind) const;
    std::vector<const Player*> search(const std::string& query) const;

private:
    struct Fielding { std::string team, league, position; int games = 0, errors = 0, file = 0; };
    using Season = std::pair<std::string, int>;  // player id and year

    const Player& pick(const std::string& query, const Kind* kind) const;
    void read(std::istream& in, const std::string& source);
    // A file with a Year column holds selected players from many seasons, plus a
    // "League Total" row for each league they are to be compared with.
    void loadFielding(const std::vector<std::string>& cells,
                      const Columns& columns, int year);
    void estimateSkills();

    std::map<std::pair<std::string, int>, Club> clubs_;
    std::map<Season, std::vector<Fielding>> fielding_;
    // Games and errors by year, league and position.
    std::map<int, std::map<std::pair<std::string, std::string>, std::pair<double, double>>> fieldingYears_;
    std::vector<Player> players_;
    std::map<int, std::vector<size_t>> byYear_;
    std::set<std::string> loaded_;  // one key per row in players_, to spot repeats
    std::set<int> wholeFielding_;  // seasons whose every fielder is loaded
    int files_ = 0;
};
