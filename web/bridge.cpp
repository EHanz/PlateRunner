// What the web page calls. Every function returns JSON text that stays valid
// until the next call.
#include <emscripten.h>

#include <algorithm>
#include <functional>
#include <cstdio>
#include <map>
#include <sstream>
#include <stdexcept>

#include "Pitches.h"
#include "Sim.h"
#include "Stats.h"

namespace {

std::string reply;

const Database& db() {
    static const Database loaded = [] {
        Database d;
        d.loadDirectory("data");
        return d;
    }();
    return loaded;
}

std::string quote(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + '"';
}

std::string playersJson(const std::vector<Player>& players, const std::vector<std::string>& positions) {
    std::string out = "[";
    for (size_t i = 0; i < players.size(); ++i) {
        const Player& p = players[i];
        out += (out.size() > 1 ? "," : "") + ("{\"name\":" + quote(p.name)) + ",\"hand\":\"" + p.hand +
               "\",\"pos\":" + quote(i < positions.size() ? positions[i] : "") + ",\"line\":" + quote(p.line) + "}";
    }
    return out + "]";
}

std::string numbersJson(const std::vector<Player>& players, const std::function<double(const Player&)>& number) {
    std::string out;
    for (const Player& p : players) out += (out.empty() ? "[" : ",") + std::to_string(number(p));
    return (out.empty() ? "[" : out) + "]";
}

// Error ratio at each lineup spot, by batter and then reserve; 0 if out of position.
std::string glovesJson(const Team& team) {
    std::string out = "[";
    for (const auto& man : team.gloves) {
        out += out.size() > 1 ? ",[" : "[";
        for (int b = 0; b < 9; ++b)
            out += (b ? "," : "") + std::to_string(man[b] >= kOutOfPosition ? 0.0 : man[b]);
        out += "]";
    }
    return out + "]";
}

double worth(const Team& team) {
    double runs = 0;
    for (const Player& p : team.batters) runs += runsPerGame(p);
    for (const Player& p : team.pitchers) runs += runsPerGame(p);
    return runs;
}

// Fewer plate appearances (or batters faced) than this say too little to list.
constexpr int kListed = 100;

std::string roleOf(const Player& p) {
    return p.kind == Kind::Batter ? "bat" : p.starts * 2 >= p.games ? "SP" : "RP";
}

// Played enough to be drafted, and to be what others are measured against.
bool isRegular(const Player& p) {
    const std::string role = roleOf(p);
    return p.pa >= (role == "bat" ? 300 : role == "SP" ? 400 : 150);
}

// What the simulation expects of a player against average opposition, one number
// per skill, higher being better. Batters: hitting for average, power, drawing
// walks, making contact, stealing. Pitchers: strikeouts, control, preventing
// homers, preventing other hits.
std::vector<double> skills(const Player& p) {
    static const Player bat = averagePlayer(Kind::Batter, "bat"), arm = averagePlayer(Kind::Pitcher, "arm");
    if (p.kind == Kind::Batter) {
        const Rates r = matchup(p, arm);
        const double atBats = 1 - r[BB] - r[HBP];
        return {(r[B1] + r[B2] + r[B3] + r[HR]) / atBats, (r[B2] + 2 * r[B3] + 3 * r[HR]) / atBats,
                r[BB] + r[HBP], -r[SO] / atBats, p.stealAttempt * p.stealSuccess};
    }
    const Rates r = matchup(bat, p);
    const double inPlay = r[OUT] + r[B1] + r[B2] + r[B3];
    return {r[SO], -r[BB] - r[HBP], -r[HR], -(r[B1] + r[B2] + r[B3]) / inPlay};
}

// The same skills as the share of regulars in his role he beats, 1 to 99.
std::vector<int> grades(const Player& p) {
    static const auto regulars = [] {
        std::map<std::string, std::vector<std::vector<double>>> all;
        for (const Player& q : db().players()) {
            if (!isRegular(q) || !q.wholeSeason) continue;  // stars alone would set the bar too high
            const std::vector<double> s = skills(q);
            auto& columns = all[roleOf(q)];
            columns.resize(s.size());
            for (size_t i = 0; i < s.size(); ++i) columns[i].push_back(s[i]);
        }
        for (auto& role : all)
            for (auto& column : role.second) std::sort(column.begin(), column.end());
        return all;
    }();
    std::vector<int> out;
    const std::vector<double> s = skills(p);
    const auto role = regulars.find(roleOf(p));
    for (size_t i = 0; i < s.size(); ++i) {
        if (role == regulars.end()) { out.push_back(50); continue; }
        const auto& column = role->second[i];
        const double below = std::lower_bound(column.begin(), column.end(), s[i]) - column.begin();
        out.push_back(std::min(99, std::max(1, static_cast<int>(100 * below / column.size() + .5))));
    }
    return out;
}

template <class F>
const char* answer(F f) {
    try {
        reply = f();
    } catch (const std::exception& e) {
        reply = "{\"error\":" + quote(e.what()) + "}";
    }
    return reply.c_str();
}

}  // namespace

extern "C" {

// Clubs with enough players to field a side: [["NYY 1927", "New York Yankees",
// strength], ...]. Strength is runs per game above average, for seeding, or null
// for a club that has a name here but not enough players.
EMSCRIPTEN_KEEPALIVE const char* pr_clubs() {
    return answer([] {
        std::map<std::string, std::string> seen;
        std::set<int> whole;  // seasons with every player
        for (const Player& p : db().players()) {
            if (isTotalRow(p.team)) continue;  // traded players, not a club
            if (p.wholeSeason) whole.insert(p.year);
            std::string& name = seen[p.team + " " + std::to_string(p.year)];
            if (name.empty()) name = db().club(p.team, p.year).name;
        }
        std::string out = "[";
        for (const auto& entry : seen) {
            std::string strength = "null";
            if (whole.count(std::stoi(entry.first.substr(entry.first.size() - 4)))) try {
                strength = std::to_string(worth(loadTeam(db(), entry.first)));
            } catch (const std::runtime_error&) {
            }
            out += (out.size() > 1 ? ",[" : "[") + quote(entry.first) + "," + quote(entry.second) + "," + strength + "]";
        }
        return out + "]";
    });
}

// One game. Plays are [kind, inning, side, player, pitcher, on1, on2, on3,
// outs, awayRuns, homeRuns, pitches, moment, bunt, reserve], with pitches as in Pitches.h.
// `sides` are managed by hand, as in Manager, with calls like "12:1:0,40:4:2":
// moment, Call::What and argument. Moments have the fields of Moment, in order.
EMSCRIPTEN_KEEPALIVE const char* pr_game(const char* away, const char* home, unsigned seed, int sides,
                                         const char* calls) {
    return answer([&] {
        const Team teams[2] = {loadTeam(db(), away), loadTeam(db(), home)};
        std::vector<Play> plays;
        Rng rng(seed), pitches = pitchRng(seed);
        std::map<int, Call> said;
        std::istringstream list(calls);
        for (std::string one; std::getline(list, one, ',');) {
            int at = 0, what = 0, arg = 0;
            if (std::sscanf(one.c_str(), "%d:%d:%d", &at, &what, &arg) != 3 || what < 0 || what > Call::FIELDER)
                throw std::runtime_error("bad call: " + one);
            said[at] = {static_cast<Call::What>(what), arg};
        }
        std::vector<Player> roster[2];  // batters, then the bench
        for (int s = 0; s < 2; ++s) {
            roster[s] = teams[s].batters;
            roster[s].insert(roster[s].end(), teams[s].bench.begin(), teams[s].bench.end());
        }
        std::string moments;
        const Manager manager{sides, [&](const Moment& m) {
            moments += moments.empty() ? "[" : ",[";
            for (int v : {m.index, m.inning, m.side, m.batter, m.pitcher, m.faced, m.bases[0], m.bases[1],
                          m.bases[2], m.outs, m.runs[0]})
                moments += std::to_string(v) + ",";
            moments += std::to_string(m.runs[1]) + "]";
            const auto it = said.find(m.index);
            return it == said.end() ? Call{} : it->second;
        }};
        Matchup(teams[0], teams[1]).play(rng, nullptr, &plays, &pitches, sides ? &manager : nullptr);
        std::string out = "{\"teams\":[";
        for (int s = 0; s < 2; ++s)
            out += (s ? ",{\"lineup\":" : "{\"lineup\":") + playersJson(teams[s].batters, teams[s].positions) +
                   ",\"staff\":" + playersJson(teams[s].pitchers, {}) + ",\"limits\":" +
                   numbersJson(teams[s].pitchers, [](const Player& p) { return battersPerGame(p); }) + ",\"steals\":[" +
                   numbersJson(roster[s], [](const Player& p) { return stealChance(p, 0); }) + "," +
                   numbersJson(roster[s], [](const Player& p) { return stealChance(p, 1); }) +
                   "],\"bench\":" + playersJson(teams[s].bench, {}) + ",\"worth\":" +
                   numbersJson(roster[s], [](const Player& p) { return runsPerGame(p); }) + ",\"gloves\":" +
                   glovesJson(teams[s]) + "}";
        out += "],\"moments\":[" + moments + "],\"plays\":[";
        for (size_t i = 0; i < plays.size(); ++i) {
            const Play& p = plays[i];
            out += i ? ",[" : "[";
            for (int v : {p.kind, p.inning, p.side, p.player, p.pitcher, p.bases[0], p.bases[1], p.bases[2],
                          p.outs, p.runs[0]})
                out += std::to_string(v) + ",";
            out += std::to_string(p.runs[1]) + ",\"" + p.pitches + "\"," + std::to_string(p.moment) + "," +
                   std::to_string(p.bunt) + "," + std::to_string(p.reserve) + "]";
        }
        return out + "]}";
    });
}

// The same strength for any one team.
EMSCRIPTEN_KEEPALIVE const char* pr_strength(const char* team) {
    return answer([&] { return std::to_string(worth(loadTeam(db(), team))); });
}

// Everyone worth listing: [id, year, role, name, club, positions, stats, runs per
// game above average, whether he played enough to be drafted]. Role is "bat", "SP" or "RP"; positions are
// most-played first and leave out DH, which any batter can fill.
EMSCRIPTEN_KEEPALIVE const char* pr_pool() {
    return answer([] {
        std::string out = "[";
        for (const Player& p : db().players()) {
            if (p.id.empty() || p.pa < kListed) continue;
            const std::string role = roleOf(p);
            std::string positions;
            if (p.kind == Kind::Batter) {
                std::multimap<int, std::string, std::greater<int>> played;
                for (const char* at : {"C", "1B", "2B", "3B", "SS", "OF"}) {
                    const int games = db().gamesAt(p, at);
                    if (games >= 15) played.emplace(games, at);
                }
                for (const auto& entry : played) positions += (positions.empty() ? "" : " ") + entry.second;
            }
            out += (out.size() > 1 ? ",[" : "[") + quote(p.id) + "," + std::to_string(p.year) + "," + quote(role) +
                   "," + quote(p.name) + "," + quote(p.team) + "," + quote(positions) + "," + quote(p.line) + "," +
                   std::to_string(runsPerGame(p)) + (isRegular(p) ? ",1]" : ",0]");
        }
        return out + "]";
    });
}

// One person's listed seasons, oldest first: [year, role, club, hand, games,
// starts, saves, plate appearances, [count of each Event], [grade of each skill]].
EMSCRIPTEN_KEEPALIVE const char* pr_seasons(const char* id) {
    return answer([&] {
        std::vector<const Player*> own;
        for (const Player& p : db().players())
            if (p.id == id && p.pa >= kListed) own.push_back(&p);
        std::stable_sort(own.begin(), own.end(), [](const Player* a, const Player* b) { return a->year < b->year; });
        std::string out = "[";
        for (const Player* p : own) {
            out += (out.size() > 1 ? ",[" : "[") + std::to_string(p->year) + "," + quote(roleOf(*p)) + "," +
                   quote(p->team) + "," + quote(std::string(1, p->hand));
            for (int n : {p->games, p->starts, p->saves, p->pa}) out += "," + std::to_string(n);
            out += ",[";
            for (int e = 0; e < NUM_EVENTS; ++e)
                out += (e ? "," : "") + std::to_string(static_cast<int>(p->counts[e] + .5));
            out += "],[";
            const std::vector<int> marks = grades(*p);
            for (size_t i = 0; i < marks.size(); ++i) out += (i ? "," : "") + std::to_string(marks[i]);
            out += "]]";
        }
        return out + "]";
    });
}

// One duel of `pa` turns each: the result of every turn (A, B, A, B, ... or, for
// a batter against a pitcher, their shared turns), the pitches of each, what each kind of result is
// worth in runs to the batter, and how often each player wins such a duel.
EMSCRIPTEN_KEEPALIVE const char* pr_duel(const char* first, const char* second, int pa, unsigned seed) {
    return answer([&] {
        const Player &a = db().find(first), &b = db().find(second);
        const EventTable tables[2] = {duelTable(a, b), duelTable(b, a)};
        const DuelResult odds = duel(a, b, 10000, pa, 1);
        const PitchModel models[2] = {PitchModel(duelRates(a, b)), PitchModel(duelRates(b, a))};
        Rng rng(seed), pitches = pitchRng(seed);
        std::string thrown, out = "{\"players\":" + playersJson({a, b}, {}) + ",\"events\":[";
        for (int i = 0; i < pa * (odds.direct ? 1 : 2); ++i) {
            const int turn = odds.direct ? 0 : i % 2;
            const Event event = tables[turn].roll(rng);
            out += (i ? "," : "") + std::to_string(event);
            thrown += (i ? ",\"" : "\"") + models[turn].draw(event, pitches) + "\"";
        }
        out += "],\"pitches\":[" + thrown + "],\"runs\":[";
        for (int e = 0; e < NUM_EVENTS; ++e)
            out += (e ? "," : "") + std::to_string(eventRuns(static_cast<Event>(e)));
        return out + "],\"odds\":[" + std::to_string(odds.wins[0] / 10000.0) + "," +
               std::to_string(odds.wins[1] / 10000.0) + "]}";
    });
}

// Share of `games` that the away team wins, 0 to 1.
EMSCRIPTEN_KEEPALIVE const char* pr_odds(const char* away, const char* home, int games) {
    return answer([&] {
        const GamesResult r = simulateGames(loadTeam(db(), away), loadTeam(db(), home), games, 1);
        return std::to_string(double(r.wins[0]) / r.games);
    });
}
}
