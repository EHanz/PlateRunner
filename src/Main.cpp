#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "Pitches.h"
#include "Sim.h"
#include "Stats.h"

namespace {

const char* const kUsage =
    "PlateRunner - head-to-head baseball simulator\n"
    "\n"
    "  players [NAME]     list or search the loaded players\n"
    "  duel A B           simulate two players head to head\n"
    "  game AWAY HOME     simulate many games between two teams\n"
    "  play AWAY HOME     play one game with play-by-play\n"
    "\n"
    "Players: \"Aaron Judge\", \"judge 2024\", or bat:/pit: to force a role.\n"
    "Teams:   a team file (teams/legends.txt) or a club (\"NYY 2024\").\n"
    "\n"
    "Options: --sims N   simulations to run (default 100000)\n"
    "         --pa N     plate appearances per duel (default 50)\n"
    "         --seed N   repeat an exact result\n"
    "         --data DIR folder of stats CSV files (default data)\n"
    "\n"
    "Run with no command for an interactive prompt.\n";

struct Options {
    uint64_t sims = 100000;
    int pa = 50;
    uint64_t seed = 0;
    bool seeded = false;
    std::string data = "data";
    std::vector<std::string> args;
};

uint64_t number(const std::string& flag, const std::string& text, uint64_t min, uint64_t max) {
    if (text.empty() || text.size() > 19 || text.find_first_not_of("0123456789") != std::string::npos ||
        std::stoull(text) < min || std::stoull(text) > max)
        throw std::runtime_error(flag + " needs a whole number from " + std::to_string(min) + " to " +
                                 std::to_string(max));
    return std::stoull(text);
}

Options parse(const std::vector<std::string>& words, Options o = {}) {
    o.args.clear();
    for (size_t i = 0; i < words.size(); ++i) {
        const std::string& w = words[i];
        if (w.compare(0, 2, "--") != 0 || w == "--help") { o.args.push_back(w); continue; }
        if (i + 1 >= words.size()) throw std::runtime_error(w + " needs a value");
        const std::string& value = words[++i];
        if (w == "--sims") o.sims = number(w, value, 1, 1000000000);
        else if (w == "--pa") o.pa = static_cast<int>(number(w, value, 1, 100000));
        else if (w == "--seed") { o.seed = number(w, value, 0, 9999999999999999999ull); o.seeded = true; }
        else if (w == "--data") o.data = value;
        else throw std::runtime_error("unknown option " + w);
    }
    return o;
}

double pct(uint64_t part, uint64_t whole) { return whole ? 100.0 * part / whole : 0; }

void bar(const std::string& name, double percent) {
    std::printf("  %-28s %5.1f%%  %s\n", name.c_str(), percent,
                std::string(static_cast<size_t>(percent / 2.5 + 0.5), '#').c_str());
}

void printPlayer(const Player& p, const std::string& position = "") {
    std::printf("  %-3s%-28s %-4s %s  %s\n", position.c_str(), p.label().c_str(), p.team.c_str(),
                p.kind == Kind::Batter ? "BAT" : "PIT", p.line.c_str());
}

void printSlash(const char* title, const std::array<uint64_t, NUM_EVENTS>& e) {
    double pa = 0;
    for (uint64_t n : e) pa += n;
    // Sacrifices are not modelled, so every non-walk counts as an at-bat.
    const double ab = pa - e[BB] - e[HBP], h = e[B1] + e[B2] + e[B3] + e[HR];
    std::printf("  %-28s AVG %.3f  OBP %.3f  SLG %.3f  HR %.1f%%  BB %.1f%%  SO %.1f%%\n", title,
                ab ? h / ab : 0, (h + e[BB] + e[HBP]) / pa,
                ab ? (h + e[B2] + 2.0 * e[B3] + 3.0 * e[HR]) / ab : 0, 100 * e[HR] / pa, 100 * e[BB] / pa,
                100 * e[SO] / pa);
}

void cmdPlayers(const Database& db, const std::string& query) {
    const auto hits = db.search(query);
    const size_t shown = std::min<size_t>(hits.size(), 25);
    for (size_t i = 0; i < shown; ++i) printPlayer(*hits[i]);
    if (hits.empty()) std::printf("No players match '%s'.\n", query.c_str());
    else if (shown < hits.size()) std::printf("  ... and %zu more\n", hits.size() - shown);
}

void cmdDuel(const Database& db, const Options& o) {
    const Player &a = db.find(o.args[1]), &b = db.find(o.args[2]);
    const DuelResult r = duel(a, b, o.sims, o.pa, o.seed);
    printPlayer(a);
    printPlayer(b);
    std::printf("\n%llu duels of %d plate appearances, ", static_cast<unsigned long long>(o.sims), o.pa);
    if (r.direct) {
        const bool aBats = a.kind == Kind::Batter;
        std::printf("facing each other.\n%s wins a duel by out-hitting league average.\n\n",
                    (aBats ? a : b).name.c_str());
        printSlash(((aBats ? a : b).name + ":").c_str(), r.events[0]);
    } else {
        std::printf("each against average %s.\n%s run value wins.\n\n",
                    a.kind == Kind::Batter ? "pitching" : "hitting",
                    a.kind == Kind::Batter ? "Higher" : "Lower");
        const char* suffix = a.kind == Kind::Batter ? ":" : " allows:";
        printSlash((a.name + suffix).c_str(), r.events[0]);
        printSlash((b.name + suffix).c_str(), r.events[1]);
    }
    std::printf("\n");
    bar(a.label(), pct(r.wins[0], o.sims));
    bar(b.label(), pct(r.wins[1], o.sims));
    if (r.ties) bar("Tied", pct(r.ties, o.sims));
}

void printTeams(const Team& away, const Team& home) {
    for (const Team* t : {&away, &home}) {
        std::printf("%s\n", t->name.c_str());
        for (size_t i = 0; i < t->batters.size(); ++i) printPlayer(t->batters[i], t->positions[i]);
        for (const Player& p : t->pitchers) printPlayer(p);
        std::printf("\n");
    }
}

void cmdGame(const Database& db, const Options& o) {
    const Team away = loadTeam(db, o.args[1]), home = loadTeam(db, o.args[2]);
    const GamesResult r = simulateGames(away, home, o.sims, o.seed);
    printTeams(away, home);
    std::printf("%llu games\n\n", static_cast<unsigned long long>(r.games));
    bar(away.name, pct(r.wins[0], r.games));
    bar(home.name, pct(r.wins[1], r.games));
    const size_t top = std::max_element(r.scores.begin(), r.scores.end()) - r.scores.begin();
    std::printf("\n  Average score      %.2f - %.2f\n  Most common score  %zu - %zu\n"
                "  Extra innings      %.1f%%\n  Shutouts           %.1f%%\n",
                double(r.runs[0]) / r.games, double(r.runs[1]) / r.games, top / 32, top % 32,
                pct(r.extras, r.games), pct(r.shutouts, r.games));
}

void cmdPlay(const Database& db, const Options& o) {
    const Team away = loadTeam(db, o.args[1]), home = loadTeam(db, o.args[2]);
    Rng rng(o.seed), pitches = pitchRng(o.seed);
    std::cout << "Pitches: B ball, C called strike, S swinging strike, F foul, X in play, H hit batter\n";
    const GameResult g = Matchup(away, home).play(rng, &std::cout, nullptr, &pitches);
    std::cout << "\n" << (g.runs[0] > g.runs[1] ? away : home).name << " win "
              << std::max(g.runs[0], g.runs[1]) << "-" << std::min(g.runs[0], g.runs[1])
              << "   (replay with --seed " << o.seed << ")\n" << std::flush;
}

void run(const Database& db, Options o) {
    if (!o.seeded) o.seed = std::random_device{}();
    const std::string& cmd = o.args[0];
    if (cmd == "players") {
        std::string query;
        for (size_t i = 1; i < o.args.size(); ++i) query += (i > 1 ? " " : "") + o.args[i];
        cmdPlayers(db, query);
        return;
    }
    if (cmd != "duel" && cmd != "game" && cmd != "play")
        throw std::runtime_error("unknown command '" + cmd + "' (try help)");
    if (o.args.size() != 3)
        throw std::runtime_error(cmd + " needs exactly two names; put quotes around names with spaces");
    if (cmd == "duel") cmdDuel(db, o);
    else if (cmd == "game") cmdGame(db, o);
    else cmdPlay(db, o);
}

// Splits on spaces, keeping "quoted words" together.
std::vector<std::string> splitWords(const std::string& line) {
    std::vector<std::string> words;
    std::string word;
    bool quoted = false, started = false;
    for (char c : line) {
        if (c == '"') { quoted = !quoted; started = true; }
        else if (!quoted && (c == ' ' || c == '\t' || c == '\r')) {
            if (started) words.push_back(word);
            word.clear();
            started = false;
        } else { word += c; started = true; }
    }
    if (started) words.push_back(word);
    return words;
}

void interactive(const Database& db, const Options& defaults) {
    std::printf("PlateRunner: %zu player seasons loaded. Type help, or quit to leave.\n", db.players().size());
    std::string line;
    while (std::printf("\n> "), std::fflush(stdout), std::getline(std::cin, line)) {
        try {
            const Options o = parse(splitWords(line), defaults);
            if (o.args.empty()) continue;
            if (o.args[0] == "quit" || o.args[0] == "exit") return;
            if (o.args[0] == "help") std::printf("%s", kUsage);
            else run(db, o);
        } catch (const std::exception& e) {
            std::printf("%s\n", e.what());
        }
    }
    std::printf("\n");
}

}  // namespace

int main(int argc, char** argv) {
    try {
        const Options o = parse(std::vector<std::string>(argv + 1, argv + argc));
        if (!o.args.empty() && (o.args[0] == "help" || o.args[0] == "--help")) {
            std::printf("%s", kUsage);
            return 0;
        }
        Database db;
        db.loadDirectory(o.data);
        if (o.args.empty()) interactive(db, o);
        else run(db, o);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
