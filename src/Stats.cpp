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

// League-average plate appearances blended into every player, so somebody who
// went 2-for-3 all year is not treated as a .667 hitter.
const double kPriorPa = 50;

// With fewer plate appearances or teams than this, the rows are a team page or
// a hand-picked list, and their totals are no use as a league average.
const double kMinLeaguePa = 5000;
const size_t kMinLeagueTeams = 4;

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
    const std::map<std::string, size_t>& columns;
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

// "2TM", "3TM" or, on older exports, "TOT".
bool isTotalRow(const std::string& team) {
    return team == "TOT" || (team.size() == 3 && std::isdigit(static_cast<unsigned char>(team[0])) &&
                             team.compare(1, 2, "TM") == 0);
}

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

void computeRatios(Player& p, Rates league) {
    Rates base = baseRates();
    if (p.kind == Kind::Pitcher) {
        poolHits(league);
        poolHits(base);
    }
    const double leagueTotal = sum(league);
    for (int e = 0; e < NUM_EVENTS; ++e) {
        const double lg = league[e] / leagueTotal;
        const double mine = (p.counts[e] + kPriorPa * lg) / (p.pa + kPriorPa);
        // It is easier to be many times better than average at something rare:
        // Ruth homered at 9x the 1927 rate, but nobody could at 9x the 2024
        // rate. Relative spread falls roughly with the square root of how
        // common an event is, so ratios from rarer eras are pulled in by that.
        const double era = std::min(1.0, std::sqrt(lg / base[e]));
        p.ratio[e] = lg > 0 ? std::pow(mine / lg, era) : 1.0;
    }
    if (p.kind == Kind::Pitcher) p.ratio[B2] = p.ratio[B3] = p.ratio[B1];
}

}  // namespace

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
        load(in, path.filename().string());
    }
}

void Database::load(std::istream& in, const std::string& source) {
    int year = 0;
    if (source.size() >= 4 && allDigits(source.substr(0, 4))) year = std::stoi(source.substr(0, 4));

    std::map<std::string, size_t> columns;
    bool pitching = false;
    std::vector<Player> loaded;
    std::string line, totalName;

    while (std::getline(in, line)) {
        if (line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
        const std::vector<std::string> cells = splitCsv(line);

        // Exports start with a notice and may repeat the header mid-table.
        const bool isHeader = std::any_of(cells.begin(), cells.end(), [](const std::string& c) {
            return c == "Player" || c == "Name";
        });
        if (isHeader) {
            columns.clear();
            for (size_t i = 0; i < cells.size(); ++i) columns.emplace(cells[i], i);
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
        p.games = row.num("G");

        // A traded player has a combined row followed by one per team; keep the
        // combined one.
        const std::string key = p.id.empty() ? p.name : p.id;
        if (isTotalRow(p.team)) totalName = key;
        else if (key == totalName) continue;
        else totalName.clear();

        p.kind = pitching ? Kind::Pitcher : Kind::Batter;
        if (pitching) readPitcher(row, p);
        else readBatter(row, p);
        if (p.pa <= 0) continue;
        if (std::any_of(p.counts.begin(), p.counts.end(), [](double c) { return c < 0; }))
            throw std::runtime_error(source + ": impossible stat line for " + p.name);
        loaded.push_back(p);
    }
    if (columns.empty()) throw std::runtime_error(source + ": no header row with a Player column");

    // Compare each player with his own league. Leagues in one file can differ a
    // lot, and some (the 1927 Negro Leagues) have no batter strikeouts recorded.
    struct League { Rates counts{}; std::set<std::string> teams; };
    std::map<std::string, League> leagues;
    for (const Player& p : loaded) {
        League& league = leagues[p.league];
        for (int e = 0; e < NUM_EVENTS; ++e) league.counts[e] += p.counts[e];
        league.teams.insert(p.team);
    }
    // Everyone else, such as a player traded between leagues, is compared with
    // the fully recorded leagues combined, or failing that with MLB 2024.
    Rates combined{};
    std::map<std::string, Rates> baselines;
    for (const auto& entry : leagues) {
        const League& league = entry.second;
        if (sum(league.counts) < kMinLeaguePa || league.teams.size() < kMinLeagueTeams) continue;
        baselines[entry.first] = league.counts;
        if (league.counts[SO] > 0)
            for (int e = 0; e < NUM_EVENTS; ++e) combined[e] += league.counts[e];
    }
    if (sum(combined) == 0) combined = kBaseCounts;
    for (Player& p : loaded) {
        const auto it = baselines.find(p.league);
        computeRatios(p, it == baselines.end() ? combined : it->second);
        players_.push_back(p);
    }
}

std::vector<const Player*> Database::search(const std::string& query) const {
    std::string q = fold(trim(query));
    int year = 0;
    if (q.size() >= 4 && allDigits(q.substr(q.size() - 4)) &&
        (q.size() == 4 || q[q.size() - 5] == ' ')) {
        year = std::stoi(q.substr(q.size() - 4));
        q = trim(q.substr(0, q.size() - 4));
    }
    std::vector<const Player*> hits;
    bool exact = false;
    for (const Player& p : players_) {
        if (year && p.year != year) continue;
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
    // Same name: latest season first, then the role he played most.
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
