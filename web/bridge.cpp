// What the web page calls. Every function returns JSON text that stays valid
// until the next call.
#include <emscripten.h>

#include <functional>
#include <map>
#include <stdexcept>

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

double worth(const Team& team) {
    double runs = 0;
    for (const Player& p : team.batters) runs += runsPerGame(p);
    for (const Player& p : team.pitchers) runs += runsPerGame(p);
    return runs;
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
// strength], ...]. Strength is runs per game above average, for seeding.
EMSCRIPTEN_KEEPALIVE const char* pr_clubs() {
    return answer([] {
        std::map<std::string, std::string> seen;
        for (const Player& p : db().players()) {
            if (isTotalRow(p.team)) continue;  // traded players, not a club
            std::string& name = seen[p.team + " " + std::to_string(p.year)];
            if (name.empty()) name = db().club(p.team, p.year).name;
        }
        std::string out = "[";
        for (const auto& entry : seen) {
            double strength = 0;
            try {
                const Team team = loadTeam(db(), entry.first);
                strength = worth(team);
            } catch (const std::runtime_error&) {
                continue;
            }
            out += (out.size() > 1 ? ",[" : "[") + quote(entry.first) + "," + quote(entry.second) + "," + std::to_string(strength) + "]";
        }
        return out + "]";
    });
}

// One game. Plays are [kind, inning, side, player, pitcher, on1, on2, on3,
// outs, awayRuns, homeRuns].
EMSCRIPTEN_KEEPALIVE const char* pr_game(const char* away, const char* home, unsigned seed) {
    return answer([&] {
        const Team teams[2] = {loadTeam(db(), away), loadTeam(db(), home)};
        std::vector<Play> plays;
        Rng rng(seed);
        Matchup(teams[0], teams[1]).play(rng, nullptr, &plays);
        std::string out = "{\"teams\":[";
        for (int s = 0; s < 2; ++s)
            out += (s ? ",{\"lineup\":" : "{\"lineup\":") + playersJson(teams[s].batters, teams[s].positions) +
                   ",\"staff\":" + playersJson(teams[s].pitchers, {}) + "}";
        out += "],\"plays\":[";
        for (size_t i = 0; i < plays.size(); ++i) {
            const Play& p = plays[i];
            out += i ? ",[" : "[";
            for (int v : {p.kind, p.inning, p.side, p.player, p.pitcher, p.bases[0], p.bases[1], p.bases[2],
                          p.outs, p.runs[0]})
                out += std::to_string(v) + ",";
            out += std::to_string(p.runs[1]) + "]";
        }
        return out + "]}";
    });
}

// The same strength for any one team.
EMSCRIPTEN_KEEPALIVE const char* pr_strength(const char* team) {
    return answer([&] { return std::to_string(worth(loadTeam(db(), team))); });
}

// Everyone good enough to draft: [id, year, role, name, club, positions, stats,
// runs per game above average]. Role is "bat", "SP" or "RP"; positions are
// most-played first and leave out DH, which any batter can fill.
EMSCRIPTEN_KEEPALIVE const char* pr_pool() {
    return answer([] {
        std::string out = "[";
        for (const Player& p : db().players()) {
            if (p.id.empty()) continue;
            std::string role = "bat", positions;
            if (p.kind == Kind::Pitcher) {
                role = p.starts * 2 >= p.games ? "SP" : "RP";
                if (p.pa < (role == "SP" ? 400 : 150)) continue;
            } else {
                if (p.pa < 300) continue;
                std::multimap<int, std::string, std::greater<int>> played;
                for (const char* at : {"C", "1B", "2B", "3B", "SS", "OF"}) {
                    const int games = db().gamesAt(p, at);
                    if (games >= 15) played.emplace(games, at);
                }
                for (const auto& entry : played) positions += (positions.empty() ? "" : " ") + entry.second;
            }
            out += (out.size() > 1 ? ",[" : "[") + quote(p.id) + "," + std::to_string(p.year) + "," + quote(role) +
                   "," + quote(p.name) + "," + quote(p.team) + "," + quote(positions) + "," + quote(p.line) + "," +
                   std::to_string(runsPerGame(p)) + "]";
        }
        return out + "]";
    });
}

// One duel of `pa` turns each: the result of every turn (A, B, A, B, ... or, for
// a batter against a pitcher, their shared turns), what each kind of result is
// worth in runs to the batter, and how often each player wins such a duel.
EMSCRIPTEN_KEEPALIVE const char* pr_duel(const char* first, const char* second, int pa, unsigned seed) {
    return answer([&] {
        const Player &a = db().find(first), &b = db().find(second);
        const EventTable tables[2] = {duelTable(a, b), duelTable(b, a)};
        const DuelResult odds = duel(a, b, 10000, pa, 1);
        Rng rng(seed);
        std::string out = "{\"players\":" + playersJson({a, b}, {}) + ",\"events\":[";
        for (int i = 0; i < pa * (odds.direct ? 1 : 2); ++i)
            out += (i ? "," : "") + std::to_string(tables[odds.direct ? 0 : i % 2].roll(rng));
        out += "],\"runs\":[";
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
