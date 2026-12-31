#include "Stats.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>

//                         OUT    SO     BB     HBP   1B     2B    3B   HR
const Rates kBaseCounts = {84480, 41197, 14929, 2020, 25902, 7771, 697, 5453};

namespace {

// How many league-average plate appearances to blend into each stat. Stats that
// barely repeat from year to year, such as doubles or homers allowed, need the
// most. Chosen to best predict the following season over 2009-2018.
//                            OUT SO   BB   HBP  1B   2B    3B   HR
const Rates kBatterPrior = {0, 100, 200, 200, 200, 1600, 800, 200};
const Rates kPitcherPrior = {0, 200, 400, 800, 800, 0, 0, 1600};

// Weight of this season and the two before it, when they are loaded.
const double kSeasonWeight[] = {1.0, 0.8, 0.6};

// League-average games blended into a fielder's error rate.
const double kErrorPriorGames = 75;

// Hits and homers move by about the square root of a park's effect on runs.
const double kParkExponent = 0.5;

// With fewer plate appearances or teams than this, the rows are a team page or
// a hand-picked list, and their totals are no use as a league average.
const double kMinLeaguePa = 5000;
const size_t kMinLeagueTeams = 4;
const char* const kLeagueTotal = "League Total";

double sum(const Rates& r) {
    double total = 0;
    for (double x : r) total += x;
    return total;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool allDigits(const std::string& s) {
    return !s.empty() && std::all_of(s.begin(), s.end(),
                                     [](unsigned char c) { return std::isdigit(c); });
}

// One CSV row addressed by column name.
struct Row {
    const Columns& columns;
    const std::vector<std::string>& cells;

    std::string text(const char* name) const {
        auto it = columns.find(name);
        return it == columns.end() || it->second >= cells.size() ? "" : cells[it->second];
    }
    std::string text(const char* name, const char* olderName) const {
        std::string s = text(name);
        return s.empty() ? text(olderName) : s;
    }
    bool has(const char* name) const { return !text(name).empty(); }
    int num(const char* name) const { return std::atoi(text(name).c_str()); }
};

std::string rate3(double x) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%.3f", x);
    return buf[0] == '0' ? buf + 1 : buf;
}

void readBatter(const Row& row, Player& p) {
    const int ab = row.num("AB"), h = row.num("H"), d = row.num("2B"), t = row.num("3B");
    const int hr = row.num("HR"), bb = row.num("BB"), so = row.num("SO"), hbp = row.num("HBP");
    const int sf = row.num("SF");
    p.pa = row.has("PA") ? row.num("PA") : ab + bb + hbp + sf + row.num("SH");
    p.counts[SO] = so;
    p.counts[BB] = bb;
    p.counts[HBP] = hbp;
    p.counts[B1] = h - d - t - hr;
    p.counts[B2] = d;
    p.counts[B3] = t;
    p.counts[HR] = hr;
    p.counts[OUT] = p.pa - h - bb - hbp - so;

    const int sb = row.num("SB"), cs = row.num("CS");
    const double onFirst = p.counts[B1] + bb + hbp;
    p.stealAttempt = std::min(0.9, (sb + cs) / (onFirst + 10));
    // Caught-stealing was not always recorded; assume a typical rate if not.
    p.stealSuccess = row.has("CS") ? (sb + 3.0) / (sb + cs + 4.0) : 0.65;

    const double obDenom = ab + bb + hbp + sf;
    p.line = std::to_string(p.pa) + " PA  " + rate3(ab ? double(h) / ab : 0) + "/" +
             rate3(obDenom ? (h + bb + hbp) / obDenom : 0) + "/" +
             rate3(ab ? (h + d + 2.0 * t + 3.0 * hr) / ab : 0) + "  " + std::to_string(hr) +
             " HR  " + std::to_string(sb) + " SB";
}

void readPitcher(const Row& row, Player& p) {
    const int h = row.num("H"), hr = row.num("HR"), bb = row.num("BB");
    const int so = row.num("SO"), hbp = row.num("HBP");
    p.pa = row.num("BF");
    p.starts = row.num("GS");
    p.saves = row.num("SV");
    p.counts[SO] = so;
    p.counts[BB] = bb;
    p.counts[HBP] = hbp;
    p.counts[B1] = h - hr;
    p.counts[HR] = hr;
    p.counts[OUT] = p.pa - h - bb - hbp - so;
    p.line = row.text("IP") + " IP  " + row.text("ERA") + " ERA  " + std::to_string(so) +
             " SO  " + std::to_string(bb) + " BB  " + std::to_string(hr) + " HR";
}

// Doubles and triples allowed are not in the pitching table, so for pitchers
// all non-homer hits are pooled and share one ratio.
void poolHits(Rates& r) {
    r[B1] += r[B2] + r[B3];
    r[B2] = r[B3] = 0;
}

}  // namespace

bool isTotalRow(const std::string& team) {
    return team == "TOT" || (team.size() == 3 && std::isdigit(static_cast<unsigned char>(team[0])) &&
                             team.compare(1, 2, "TM") == 0);
}

double parkHitFactor(double bpf, double share) {
    // The published factor already averages home and road, half and half.
    const double runs = 1 + (bpf / 100 - 1) * share / 0.5;
    return std::pow(std::max(0.25, runs), kParkExponent);
}

Rates baseRates() {
    Rates r = kBaseCounts;
    const double total = sum(r);
    for (double& x : r) x /= total;
    return r;
}

std::string Player::label() const { return year ? name + " " + std::to_string(year) : name; }

Player averagePlayer(Kind kind, const std::string& name) {
    Player p;
    p.name = name;
    p.kind = kind;
    p.ratio.fill(1.0);
    p.stealAttempt = 0.09;
    p.stealSuccess = 0.77;
    return p;
}

std::vector<std::string> splitCsv(const std::string& line) {
    std::vector<std::string> cells(1);
    bool quoted = false;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (quoted) {
            if (c != '"') cells.back() += c;
            else if (i + 1 < line.size() && line[i + 1] == '"') cells.back() += line[++i];
            else quoted = false;
        } else if (c == '"') {
            quoted = true;
        } else if (c == ',') {
            cells.emplace_back();
        } else {
            cells.back() += c;
        }
    }
    for (auto& cell : cells) cell = trim(cell);
    return cells;
}

std::string fold(const std::string& s) {
    // Plain letters for U+00C0..U+00FF, which UTF-8 encodes as C3 80..C3 BF.
    static const char latin[] =
        "aaaaaaaceeeeiiiidnooooo*ouuuuypsaaaaaaaceeeeiiiidnooooo/ouuuuypy";
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = s[i];
        if (c == 0xC3 && i + 1 < s.size()) out += latin[static_cast<unsigned char>(s[++i]) & 0x3F];
        else out += static_cast<char>(std::tolower(c));
    }
    return out;
}

void Database::loadDirectory(const std::string& dir) {
    namespace fs = std::filesystem;
    std::vector<fs::path> files;
    if (fs::is_directory(dir))
        for (const auto& entry : fs::directory_iterator(dir))
            if (entry.path().extension() == ".csv") files.push_back(entry.path());
    if (files.empty()) throw std::runtime_error("no .csv files found in '" + dir + "'");
    std::sort(files.begin(), files.end());
    for (const auto& path : files) {
        std::ifstream in(path);
        if (!in) throw std::runtime_error("cannot read " + path.string());
        read(in, path.filename().string());
    }
    estimateSkills();
}

void Database::load(std::istream& in, const std::string& source) {
    read(in, source);
    estimateSkills();
}

void Database::loadFielding(const std::vector<std::string>& cells,
                            const Columns& columns, int year) {
    const Row row{columns, cells};
    const bool selected = columns.count("Year") > 0;
    if (selected && wholeFielding_.count(year)) return;
    if (selected && row.text("Player") == kLeagueTotal) {
        fieldingYears_[year][{row.text("Lg"), row.text("Pos")}] = {row.num("G"), row.num("E")};
        return;
    }
    if (!selected) wholeFielding_.insert(year);
    const std::string id = row.text("Player-additional", "Name-additional");
    if (id.empty() || !row.num("G")) return;
    Fielding f;
    f.team = row.text("Team", "Tm");
    f.league = row.text("Lg");
    f.position = row.text("Pos");
    f.games = row.num("G");
    f.errors = row.num("E");
    f.file = files_;
    auto& mine = fielding_[{id, year}];
    // Rows can repeat within a file, for two spells with one club, but a match in
    // another file is the same season loaded again.
    for (const Fielding& old : mine)
        if (old.file != files_ && old.team == f.team && old.league == f.league && old.position == f.position) return;
    if (!selected) {
        auto& total = fieldingYears_[year][{f.league, f.position}];
        total.first += f.games;
        total.second += f.errors;
    }
    mine.push_back(f);
}

void Database::read(std::istream& in, const std::string& source) {
    ++files_;
    int year = 0;
    if (source.size() >= 4 && allDigits(source.substr(0, 4))) year = std::stoi(source.substr(0, 4));

    Columns columns;
    bool pitching = false;
    enum { Stats, Clubs, Gloves } table = Stats;
    std::vector<Player> loaded;
    struct League { Rates counts{}; std::set<std::string> teams; bool given = false; };
    std::map<int, std::map<std::string, League>> seasons;
    std::string line, totalName;

    while (std::getline(in, line)) {
        if (line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
        const std::vector<std::string> cells = splitCsv(line);

        // Exports start with a notice and may repeat the header mid-table.
        const bool mayBeHeader = line.find("Player") != std::string::npos ||
                                 line.find("Name") != std::string::npos || line.find("BPF") != std::string::npos;
        const bool isHeader = mayBeHeader && std::any_of(cells.begin(), cells.end(), [](const std::string& c) {
            return c == "Player" || c == "Name" || c == "BPF";
        });
        if (isHeader) {
            columns.clear();
            for (size_t i = 0; i < cells.size(); ++i) columns.emplace(cells[i], i);
            table = columns.count("BPF") ? Clubs
                    : columns.count("Pos") && columns.count("E") && !columns.count("AB") ? Gloves : Stats;
            if (table != Stats) continue;
            pitching = columns.count("BF") > 0;
            const char* const batting[] = {"AB", "H", "2B", "3B", "HR", "BB", "SO"};
            const char* const pitchingCols[] = {"BF", "H", "HR", "BB", "SO"};
            auto require = [&](const char* name) {
                if (!columns.count(name))
                    throw std::runtime_error(source + ": no '" + name +
                                             "' column (use the Standard Batting or "
                                             "Standard Pitching table)");
            };
            if (pitching) for (auto c : pitchingCols) require(c);
            else for (auto c : batting) require(c);
            continue;
        }
        if (columns.empty()) continue;

        const Row row{columns, cells};
        const bool selected = columns.count("Year") > 0;
        if (selected) year = row.num("Year");
        if (table == Gloves) {
            loadFielding(cells, columns, year);
            continue;
        }
        if (table == Clubs) {
            const double bpf = row.has("BPF") ? row.num("BPF") : 100;
            if (bpf < 50 || bpf > 200)
                throw std::runtime_error(source + ": impossible park factor for " + row.text("Team"));
            clubs_[{row.text("Team"), year}] = {row.text("Club"), bpf};
            continue;
        }
        // Team totals, league averages and ranks have no rank number.
        if (columns.count("Rk") && !allDigits(row.text("Rk"))) continue;

        Player p;
        p.name = row.text("Player", "Name");
        while (!p.name.empty() && (p.name.back() == '*' || p.name.back() == '#')) {
            p.hand = p.name.back() == '*' ? 'L' : 'S';
            p.name.pop_back();
        }
        if (p.name.empty() || p.name == "League Average") continue;
        p.team = row.text("Team", "Tm");
        p.league = row.text("Lg");
        p.id = row.text("Player-additional", "Name-additional");
        p.year = year;
        p.wholeSeason = !selected;
        p.games = row.num("G");

        // A traded player has a combined row followed by one per team; keep the
        // combined one.
        const std::string key = (p.id.empty() ? p.name : p.id) + "/" + std::to_string(year);
        if (isTotalRow(p.team)) totalName = key;
        else if (key == totalName) continue;
        else totalName.clear();

        p.kind = pitching ? Kind::Pitcher : Kind::Batter;
        if (pitching) readPitcher(row, p);
        else readBatter(row, p);
        if (p.pa <= 0) continue;
        // Old records can be incomplete, with more hits than batters faced.
        if (std::any_of(p.counts.begin(), p.counts.end(), [](double c) { return c < 0; })) {
            std::fprintf(stderr, "note: %s: skipped %s, whose numbers do not add up\n", source.c_str(),
                         p.name.c_str());
            continue;
        }
        if (selected && p.name == kLeagueTotal) {
            seasons[year][p.league].counts = p.counts;
            seasons[year][p.league].given = true;
            continue;
        }
        loaded.push_back(p);
    }
    if (columns.empty()) throw std::runtime_error(source + ": no header row with a Player column");
    if (table != Stats) return;

    // Compare each player with his own league. Leagues in one file can differ a
    // lot, and some (the 1927 Negro Leagues) have no batter strikeouts recorded.
    for (const Player& p : loaded) {
        League& league = seasons[p.year][p.league];
        if (league.given) continue;
        for (int e = 0; e < NUM_EVENTS; ++e) league.counts[e] += p.counts[e];
        league.teams.insert(p.team);
    }
    // Everyone else, such as a player traded between leagues, is compared with
    // the fully recorded leagues combined, or failing that with MLB 2024.
    std::map<int, Rates> combined;
    std::map<std::pair<int, std::string>, Rates> baselines;
    for (const auto& season : seasons) {
        Rates& all = combined[season.first];
        for (const auto& entry : season.second) {
            const League& league = entry.second;
            if (!league.given && (sum(league.counts) < kMinLeaguePa || league.teams.size() < kMinLeagueTeams)) continue;
            baselines[{season.first, entry.first}] = league.counts;
            if (league.counts[SO] > 0)
                for (int e = 0; e < NUM_EVENTS; ++e) all[e] += league.counts[e];
        }
        if (sum(all) == 0) all = kBaseCounts;
    }
    int repeats = 0;
    std::vector<std::string> added;
    for (Player& p : loaded) {
        // Two files may cover the same season. Without a year there is no telling.
        const std::string who = p.id.empty() ? p.name + "/" + std::to_string(p.pa) : p.id;
        const std::string row = who + "/" + std::to_string(p.year) + "/" + p.team +
                                (p.kind == Kind::Batter ? "/bat" : "/pit");
        if (p.year && loaded_.count(row)) {
            ++repeats;
            continue;
        }
        added.push_back(row);
        const auto it = baselines.find({p.year, p.league});
        p.leagueRates = it == baselines.end() ? combined[p.year] : it->second;
        if (p.kind == Kind::Pitcher) poolHits(p.leagueRates);
        const double total = sum(p.leagueRates);
        for (double& r : p.leagueRates) r /= total;
        byYear_[p.year].push_back(players_.size());
        players_.push_back(p);
    }
    loaded_.insert(added.begin(), added.end());
    if (repeats)
        std::fprintf(stderr, "note: %s: skipped %d player seasons already loaded from another file\n",
                     source.c_str(), repeats);
}

void Database::estimateSkills() {
    std::map<std::pair<std::string, Kind>, std::map<int, const Player*>> careers;
    for (const Player& p : players_)
        if (!p.id.empty()) careers[{p.id, p.kind}][p.year] = &p;

    for (Player& p : players_) {
        Rates base = baseRates();
        if (p.kind == Kind::Pitcher) poolHits(base);
        const Rates& prior = p.kind == Kind::Pitcher ? kPitcherPrior : kBatterPrior;
        const Rates& league = p.leagueRates;

        // Add up how far each season was above or below its own league.
        Rates above{}, weight{};
        for (int back = 0; back < 3; ++back) {
            const Player* season = back ? nullptr : &p;
            if (back && !p.id.empty()) {
                const auto& career = careers[{p.id, p.kind}];
                const auto it = career.find(p.year - back);
                if (it != career.end()) season = it->second;
            }
            if (!season) continue;
            const double park = parkHitFactor(club(season->team, season->year).bpf, 0.5);
            for (int e = SO; e < NUM_EVENTS; ++e) {
                const double lg = season->leagueRates[e];
                if (lg <= 0) continue;  // not recorded that year
                const double count = season->counts[e] / (e >= B1 ? park : 1.0);
                above[e] += kSeasonWeight[back] * (count - season->pa * lg);
                weight[e] += kSeasonWeight[back] * season->pa;
            }
        }

        Rates mine{};
        mine[OUT] = 1;
        for (int e = SO; e < NUM_EVENTS; ++e) {
            if (league[e] > 0)
                mine[e] = std::max(league[e] / 10, league[e] + above[e] / (weight[e] + prior[e]));
            mine[OUT] -= mine[e];
        }
        mine[OUT] = std::max(mine[OUT], league[OUT] / 10);

        for (int e = 0; e < NUM_EVENTS; ++e) {
            // It is easier to be many times better than average at something
            // rare: Ruth homered at 9x the 1927 rate, but nobody could at 9x
            // the 2024 rate. Relative spread falls roughly with the square root
            // of how common an event is, so ratios from rarer eras are pulled
            // in by that.
            const double era = base[e] > 0 ? std::min(1.0, std::sqrt(league[e] / base[e])) : 1.0;
            p.ratio[e] = league[e] > 0 ? std::pow(mine[e] / league[e], era) : 1.0;
        }
        if (p.kind == Kind::Pitcher) p.ratio[B2] = p.ratio[B3] = p.ratio[B1];
    }
}

const std::vector<size_t>& Database::season(int year) const {
    static const std::vector<size_t> none;
    const auto it = byYear_.find(year);
    return it == byYear_.end() ? none : it->second;
}

Club Database::club(const std::string& code, int year) const {
    const auto it = clubs_.find({code, year});
    return it == clubs_.end() ? Club{code, 100} : it->second;
}

int Database::gamesAt(const Player& p, const std::string& position, const std::string& code) const {
    int games = 0;
    const auto it = fielding_.find({p.id, p.year});
    if (it != fielding_.end())
        for (const Fielding& f : it->second)
            if (f.position == position && (code.empty() || f.team == code)) games += f.games;
    return games;
}

double Database::errorRatio(const Player& p, const std::string& position) const {
    double errors = 0, expected = 0, games = 0;
    for (int back = 0; back < 3; ++back) {
        const auto it = fielding_.find({p.id, p.year - back});
        if (it == fielding_.end()) continue;
        for (const Fielding& f : it->second) {
            if (f.position != position) continue;
            const auto& league = fieldingYears_.at(p.year - back).at({f.league, position});
            errors += kSeasonWeight[back] * f.errors;
            expected += kSeasonWeight[back] * f.games * league.second / league.first;
            games += kSeasonWeight[back] * f.games;
        }
    }
    if (expected <= 0) return 1;
    return 1 + (errors / expected - 1) * games / (games + kErrorPriorGames);
}

double Database::errorShare(int year, const std::string& position) const {
    const auto it = fieldingYears_.find(year);
    if (it == fieldingYears_.end()) return 0;
    double mine = 0, all = 0;
    for (const auto& entry : it->second) {
        all += entry.second.second;
        if (entry.first.second == position) mine += entry.second.second;
    }
    return all > 0 ? mine / all : 0;
}

std::vector<const Player*> Database::search(const std::string& query) const {
    std::string q = fold(trim(query));
    int year = 0;
    if (q.size() >= 4 && allDigits(q.substr(q.size() - 4)) &&
        (q.size() == 4 || q[q.size() - 5] == ' ')) {
        year = std::stoi(q.substr(q.size() - 4));
        q = trim(q.substr(0, q.size() - 4));
    }
    const bool byId = q.compare(0, 3, "id:") == 0;
    std::vector<const Player*> hits;
    bool exact = false;
    for (const Player& p : players_) {
        if (year && p.year != year) continue;
        if (byId) {
            if (!p.id.empty() && fold(p.id) == q.substr(3)) hits.push_back(&p);
            continue;
        }
        const std::string name = fold(p.name);
        if (name.find(q) == std::string::npos) continue;
        if (name == q && !exact) {  // a full name beats partial matches
            exact = true;
            hits.clear();
        }
        if (!exact || name == q) hits.push_back(&p);
    }
    std::stable_sort(hits.begin(), hits.end(), [](const Player* a, const Player* b) {
        return a->year != b->year ? a->year > b->year : a->pa > b->pa;
    });
    return hits;
}

const Player& Database::pick(const std::string& query, const Kind* kind) const {
    auto hits = search(query);
    if (kind)
        hits.erase(std::remove_if(hits.begin(), hits.end(),
                                  [&](const Player* p) { return p->kind != *kind; }),
                   hits.end());
    if (hits.empty())
        throw std::runtime_error("no " +
                                 std::string(!kind ? "player" : *kind == Kind::Batter ? "batter" : "pitcher") +
                                 " matches '" + query + "'");
    std::set<std::string> names;
    for (const Player* p : hits) names.insert(p->name);
    if (names.size() > 1) {
        std::string msg = "'" + query + "' matches " + std::to_string(names.size()) + " players:";
        int shown = 0;
        for (const auto& n : names) {
            if (++shown > 8) { msg += " ..."; break; }
            msg += (shown > 1 ? ", " : " ") + n;
        }
        throw std::runtime_error(msg);
    }
    // Different people can share a name. Hits come latest season first.
    std::map<std::string, const Player*> people;
    for (const Player* p : hits)
        if (!p->id.empty()) people.emplace(p->id, p);
    if (people.size() > 1) {
        std::string msg = "'" + query + "' is the name of " + std::to_string(people.size()) +
                          " players; use an id instead:";
        for (const auto& entry : people)
            msg += (entry.first == people.begin()->first ? " id:" : ", id:") + entry.first + " (" +
                   entry.second->team + " " + std::to_string(entry.second->year) + ")";
        throw std::runtime_error(msg);
    }
    // One person: latest season first, then the role he played most.
    return *hits.front();
}

const Player& Database::find(const std::string& query) const {
    if (query.compare(0, 4, "bat:") == 0) return find(query.substr(4), Kind::Batter);
    if (query.compare(0, 4, "pit:") == 0) return find(query.substr(4), Kind::Pitcher);
    return pick(query, nullptr);
}

const Player& Database::find(const std::string& query, Kind kind) const {
    return pick(query, &kind);
}
