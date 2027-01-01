#include "Sim.h"

#include "Pitches.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <fstream>
#include <functional>
#include <iomanip>
#include <ostream>
#include <stdexcept>
#include <thread>

namespace {

// Base-running odds. Typical major-league rates; together with the 2024
// baseline they reproduce real scoring (checked in tests/tests.cpp).
const double kSingleScoresFromSecond = 0.60;
const double kSingleFirstToThird = 0.28;
const double kDoubleScoresFromFirst = 0.42;
const double kErrorOnOut = 0.018;
const double kDoublePlay = 0.18;          // runner on first, under two out
const double kOutScoresFromThird = 0.52;  // under two out
const double kOutAdvancesSecond = 0.30;
const double kOutAdvancesFirst = 0.12;
const double kWildPitch = 0.022;  // or passed ball, per batter with men on

// Runs each event is worth, in thousandths, used to score duels.
//                               OUT   SO    BB   HBP  1B   2B   3B    HR
const int kRunValue[NUM_EVENTS] = {-270, -270, 310, 330, 450, 770, 1050, 1400};

// Bunts with a runner on, roughly as they go in the majors. With a runner on
// third they work less often. What is left over is a pop-up or a strikeout.
const double kBuntHit = 0.08;
const double kBuntWorks = 0.72, kSqueezeWorks = 0.56;
const double kBuntLosesRunner = 0.10, kSqueezeLosesRunner = 0.26;

// A tired pitcher, per batter past his usual number, for up to 20 batters.
const double kTiredHits = 0.02, kTiredHomers = 0.03, kTiredStrikeouts = 0.01;

const char* const kCall[NUM_EVENTS] = {"is out",  "strikes out", "walks",  "is hit by a pitch",
                                       "singles", "doubles",     "triples", "HOMERS"};

// Work is cut into a fixed number of chunks, each with its own seed, so a seed
// gives the same answer however many cores run it.
const int kChunks = 64;

void parallelChunks(uint64_t total, uint64_t seed,
                    const std::function<void(int, uint64_t, Rng&)>& body) {
    std::atomic<int> next{0};
    // Mixed first, so that seeds next to each other share no chunks.
    const uint64_t start = Rng(seed).next();
    auto worker = [&] {
        for (int c; (c = next++) < kChunks;) {
            const uint64_t n = total / kChunks + (static_cast<uint64_t>(c) < total % kChunks);
            Rng rng(Rng(start + c).next());
            body(c, n, rng);
        }
    };
#ifdef __EMSCRIPTEN__
    worker();  // the browser build has no threads
#else
    std::vector<std::thread> threads(std::max(1u, std::thread::hardware_concurrency()));
    for (auto& t : threads) t = std::thread(worker);
    for (auto& t : threads) t.join();
#endif
}

}  // namespace

Rates matchup(const Player& batter, const Player& pitcher, double park) {
    // Log5, generalised to many outcomes: league rate x batter ratio x
    // pitcher ratio, rescaled to sum to one.
    Rates r = baseRates();
    double total = 0;
    for (int e = 0; e < NUM_EVENTS; ++e) {
        r[e] *= batter.ratio[e] * pitcher.ratio[e] * (e >= B1 ? park : 1.0);
        total += r[e];
    }
    for (double& x : r) x /= total;
    return r;
}

int battersPerGame(const Player& pitcher) {
    const double perGame = pitcher.games ? double(pitcher.pa) / pitcher.games : 0;
    return std::max(3, std::min(36, static_cast<int>(std::lround(perGame))));
}

double stealChance(const Player& runner, int from) {
    // Success rates come from the times a runner chose to go. One who hardly
    // ever ran would do worse if sent at any moment.
    const double willing = std::min(1.0, runner.stealAttempt / 0.10);
    return runner.stealSuccess * (0.62 + 0.38 * willing) * (from ? 0.93 : 1.0);
}

double runsPerGame(const Player& p) {
    const bool bats = p.kind == Kind::Batter;
    const Player other = averagePlayer(bats ? Kind::Pitcher : Kind::Batter, "average");
    const Rates mine = bats ? matchup(p, other) : matchup(other, p), base = baseRates();
    double runs = 0;
    for (int e = 0; e < NUM_EVENTS; ++e) runs += (mine[e] - base[e]) * kRunValue[e] / 1000;
    // The 0.9 comes from simulating games: runs saved bunch up less than runs
    // scored. With it, this is within about 0.02 runs of full simulations.
    return bats ? runs * 4.3 : -runs * battersPerGame(p) * 0.9;
}

EventTable::EventTable(const Rates& rates) {
    double cumulative = 0;
    for (int e = 0; e < NUM_EVENTS - 1; ++e) {
        cumulative += rates[e];
        upper_[e] = static_cast<uint32_t>(std::min(cumulative * 4294967296.0, 4294967295.0));
    }
}

double eventRuns(Event e) {
    const Rates base = baseRates();
    double average = 0;
    for (int i = 0; i < NUM_EVENTS; ++i) average += base[i] * kRunValue[i];
    return (kRunValue[e] - average) / 1000;
}

Rates duelRates(const Player& p, const Player& rival) {
    const bool bats = p.kind == Kind::Batter;
    const Player average = averagePlayer(bats ? Kind::Pitcher : Kind::Batter, "average");
    const Player& other = p.kind == rival.kind ? average : rival;
    return bats ? matchup(p, other) : matchup(other, p);
}

EventTable duelTable(const Player& p, const Player& rival) { return EventTable(duelRates(p, rival)); }

DuelResult duel(const Player& a, const Player& b, uint64_t sims, int pa, uint64_t seed) {
    const bool direct = a.kind != b.kind;
    const EventTable ta = duelTable(a, b), tb = duelTable(b, a);

    // In a direct duel the bar is what an average batter does off an average
    // pitcher over the same number of plate appearances.
    double average = 0;
    const Rates base = baseRates();
    for (int e = 0; e < NUM_EVENTS; ++e) average += base[e] * kRunValue[e];
    const double bar = average * pa;

    std::vector<DuelResult> parts(kChunks);
    parallelChunks(sims, seed, [&](int chunk, uint64_t n, Rng& rng) {
        DuelResult r;
        auto run = [&](const EventTable& t, int side) {
            int value = 0;
            for (int i = 0; i < pa; ++i) {
                const Event e = t.roll(rng);
                ++r.events[side][e];
                value += kRunValue[e];
            }
            return value;
        };
        for (uint64_t i = 0; i < n; ++i) {
            const double va = run(ta, 0);
            const double vb = direct ? bar : run(tb, 1);
            // `va` is always the hitting value, so pitchers want it low.
            if (va == vb) ++r.ties;
            else ++r.wins[(va > vb) == (a.kind == Kind::Batter) ? 0 : 1];
        }
        parts[chunk] = r;
    });

    DuelResult out;
    out.direct = direct;
    for (const auto& p : parts) {
        out.ties += p.ties;
        for (int s = 0; s < 2; ++s) {
            out.wins[s] += p.wins[s];
            for (int e = 0; e < NUM_EVENTS; ++e) out.events[s][e] += p.events[s][e];
        }
    }
    return out;
}

namespace {

const char* const kSlots[] = {"C", "1B", "2B", "3B", "SS", "OF", "OF", "OF", "DH"};

// Picks a player for each slot, favouring those who batted most and then the
// positions they played most. Returns an index into `players` per slot, or -1 where nobody fits.
// `code` limits it to games for one club.
std::array<int, 9> assignPositions(const Database& db, const std::vector<const Player*>& players,
                                   const std::string& code) {
    const int kFull = 1 << 9;
    // best[mask]: top score with those slots filled, considering players so far.
    std::vector<double> best(kFull, -1);
    best[0] = 0;
    std::vector<std::vector<int>> took(players.size(), std::vector<int>(kFull, -1));
    for (size_t i = 0; i < players.size(); ++i) {
        const Player& p = *players[i];
        double worth[9], fielded = 0;
        for (int s = 0; s < 8; ++s) {
            worth[s] = s > 5 ? worth[5] : db.gamesAt(p, kSlots[s], code);  // three outfielders
            if (s < 6) fielded += worth[s];
        }
        // For a traded player, count only the part of the season spent here.
        const bool elsewhere = !code.empty() && p.team != code;
        const double pa = elsewhere && p.games ? p.pa * std::min(1.0, fielded / p.games) : p.pa;
        for (int s = 0; s < 8; ++s)
            if (worth[s] >= 15) worth[s] = pa * (0.5 + 0.5 * worth[s] / fielded);
        worth[8] = pa * 0.5;  // anyone can DH, but regulars belong in the field
        int fits[9], count = 0;  // most players fit only one or two slots
        for (int s = 0; s < 9; ++s)
            if (worth[s] > 0) fits[count++] = s;
        for (int mask = kFull - 1; mask >= 0; --mask) {
            for (int f = 0; f < count; ++f) {
                const int s = fits[f];
                if (!(mask >> s & 1)) continue;
                const double before = best[mask ^ (1 << s)];
                if (before >= 0 && before + worth[s] > best[mask]) {
                    best[mask] = before + worth[s];
                    took[i][mask] = s;
                }
            }
        }
    }
    std::array<int, 9> slots;
    slots.fill(-1);
    int mask = static_cast<int>(std::max_element(best.begin(), best.end()) - best.begin());
    for (size_t i = players.size(); i-- > 0;) {
        const int s = took[i][mask];
        if (s < 0) continue;
        slots[s] = static_cast<int>(i);
        mask ^= 1 << s;
    }
    return slots;
}

// Works out how error-prone the fielders are, after filling in who plays where
// unless the team already says.
void setDefense(const Database& db, Team& team, const std::string& code) {
    if (team.positions.empty()) {
        team.positions.assign(9, "");
        std::vector<const Player*> players;
        for (const Player& p : team.batters) {
            if (!db.hasFielding(p.year)) return;
            players.push_back(&p);
        }
        const auto slots = assignPositions(db, players, code);
        for (int s = 0; s < 9; ++s)
            if (slots[s] >= 0) team.positions[slots[s]] = kSlots[s];
    }
    team.errors = 1;
    for (int b = 0; b < 9; ++b) {
        const std::string& position = team.positions[b];
        if (position.empty() || position == "DH") continue;
        const Player& p = team.batters[b];
        const double share = db.errorShare(p.year, position) / (position == "OF" ? 3 : 1);
        team.errors += share * (db.errorRatio(p, position) - 1);
        team.errorShare[b] = share;
    }
    // How each man would do at each spot. The starters are taken as they are.
    for (size_t i = 0; i < 9 + team.bench.size(); ++i) {
        std::array<double, 9> glove;
        glove.fill(1);
        const Player& p = i < 9 ? team.batters[i] : team.bench[i - 9];
        for (size_t b = i < 9 ? i : 0; b < (i < 9 ? i + 1 : 9); ++b) {
            const std::string& position = team.positions[b];
            if (position.empty() || position == "DH" || !db.hasFielding(p.year)) continue;
            const bool knows = i < 9 || db.gamesAt(p, position) >= 10;
            glove[b] = knows ? std::min(db.errorRatio(p, position), kOutOfPosition - 0.1) : kOutOfPosition;
        }
        team.gloves.push_back(glove);
    }
}

}  // namespace

Team parseTeam(const Database& db, std::istream& in, const std::string& source) {
    Team team;
    team.name = source;
    std::string line;
    for (int number = 1; std::getline(in, line); ++number) {
        line = line.substr(0, line.find('#'));
        const size_t colon = line.find(':');
        const size_t first = line.find_first_not_of(" \t\r");
        if (first == std::string::npos) continue;
        const size_t start = colon == std::string::npos ? colon : line.find_first_not_of(" \t\r", colon + 1);
        if (start == std::string::npos)
            throw std::runtime_error(source + ":" + std::to_string(number) +
                                     ": expected 'name:', 'bat:', 'bench:' or 'pit:' and a value");
        const std::string key = line.substr(first, line.find_last_not_of(" \t", colon - 1) - first + 1);
        const std::string value = line.substr(start, line.find_last_not_of(" \t\r") - start + 1);
        if (key == "name") team.name = value;
        else if (key == "bat") team.batters.push_back(db.find(value, Kind::Batter));
        else if (std::find(std::begin(kSlots), std::end(kSlots), key) != std::end(kSlots)) {
            const auto wanted = std::count(std::begin(kSlots), std::end(kSlots), key);
            if (std::count(team.positions.begin(), team.positions.end(), key) == wanted)
                throw std::runtime_error(source + ":" + std::to_string(number) + ": too many at " + key);
            team.batters.push_back(db.find(value, Kind::Batter));
            team.positions.push_back(key);
        }
        else if (key == "bench") {
            if (team.bench.size() == kBench)
                throw std::runtime_error(source + ":" + std::to_string(number) + ": the bench holds " +
                                         std::to_string(kBench));
            team.bench.push_back(db.find(value, Kind::Batter));
        }
        else if (key == "pit") team.pitchers.push_back(db.find(value, Kind::Pitcher));
        else if (key == "park") {
            const size_t space = value.find(' ');
            const std::string code = value.substr(0, space);
            const Club club = db.club(code, space == std::string::npos ? 0 : std::atoi(value.c_str() + space));
            if (club.name == code) throw std::runtime_error(source + ": unknown park '" + value + "'");
            team.park = parkHitFactor(club.bpf, 1);
        }
        else throw std::runtime_error(source + ":" + std::to_string(number) + ": unknown key '" + key + "'");
    }
    if (team.batters.size() != 9)
        throw std::runtime_error(source + ": need 9 batters, found " + std::to_string(team.batters.size()));
    if (!team.positions.empty() && team.positions.size() != 9)
        throw std::runtime_error(source + ": use 'bat:' for all nine batters or a position for all nine");
    if (team.pitchers.empty()) throw std::runtime_error(source + ": need at least one pitcher");
    setDefense(db, team, "");
    return team;
}

Team loadTeam(const Database& db, const std::string& spec) {
    if (std::ifstream in{spec}) {
        if (in.peek() != EOF) return parseTeam(db, in, spec);
    }
    // Real club: its regulars by position (or, without fielding stats, the nine
    // busiest hitters), busiest starter, three busiest relievers.
    const size_t space = spec.find(' ');
    const std::string code = fold(spec.substr(0, space));
    const int year = space == std::string::npos ? 0 : std::atoi(spec.c_str() + space);
    std::vector<const Player*> bats, traded, starters, relievers;
    int latest = year;
    if (!year)
        for (const Player& p : db.players())
            if (p.wholeSeason && !isTotalRow(p.team) && fold(p.team) == code) latest = std::max(latest, p.year);
    for (size_t i : db.season(latest)) {
        const Player& p = db.players()[i];
        if (!p.wholeSeason) continue;
        if (isTotalRow(p.team) || fold(p.team) != code) {
            // Traded during the season: he counts if he played regularly here.
            if (p.kind == Kind::Batter && isTotalRow(p.team)) traded.push_back(&p);
            continue;
        }
        if (p.kind == Kind::Batter) bats.push_back(&p);
        else (p.starts * 2 >= p.games ? starters : relievers).push_back(&p);
    }
    if (bats.empty() && std::any_of(db.players().begin(), db.players().end(), [&](const Player& p) {
            return !p.wholeSeason && fold(p.team) == code && (!year || p.year == year);
        }))
        throw std::runtime_error("only the stars of '" + spec + "' are loaded, not the whole club; name them in a team file");
    if (bats.size() < 9 || starters.empty())
        throw std::runtime_error("'" + spec + "' is not a team file or a loaded team like 'NYY 2024'");
    auto busier = [](const Player* a, const Player* b) { return a->pa > b->pa; };
    std::stable_sort(bats.begin(), bats.end(), busier);
    std::stable_sort(starters.begin(), starters.end(), busier);
    std::stable_sort(relievers.begin(), relievers.end(), busier);
    Team team;
    const std::vector<const Player*> roster = bats;  // without anyone traded
    team.name = bats[0]->team + (latest ? " " + std::to_string(latest) : "");
    std::vector<const Player*> lineup(bats.begin(), bats.begin() + 9);
    if (db.hasFielding(latest)) {
        for (const Player* p : traded) {
            int games = 0;
            for (const char* position : {"C", "1B", "2B", "3B", "SS", "OF"})
                games += db.gamesAt(*p, position, bats[0]->team);
            if (games >= 40) bats.push_back(p);
        }
        const auto slots = assignPositions(db, bats, bats[0]->team);
        if (std::find(slots.begin(), slots.end(), -1) == slots.end()) {
            lineup.clear();
            for (int i : slots) lineup.push_back(bats[i]);
            std::stable_sort(lineup.begin(), lineup.end(), busier);
        }
    }
    for (const Player* p : lineup) team.batters.push_back(*p);
    // The bench: the busiest of the rest, one of them a catcher. Pitchers who
    // batted for themselves stay out.
    std::vector<const Player*> rest;
    for (const Player* p : roster) {
        auto same = [&](const Player* o) { return o->id == p->id && o->name == p->name && o->pa > p->pa; };
        const bool pitches = std::any_of(starters.begin(), starters.end(), same) ||
                             std::any_of(relievers.begin(), relievers.end(), same);
        if (!pitches && p->pa >= 30 && std::find(lineup.begin(), lineup.end(), p) == lineup.end()) rest.push_back(p);
    }
    auto catches = [&](const Player* p) { return db.gamesAt(*p, "C") >= 10; };
    const auto spare = std::find_if(rest.begin(), rest.end(), catches);
    if (spare != rest.end() && spare - rest.begin() >= kBench) std::iter_swap(rest.begin() + kBench - 1, spare);
    for (size_t i = 0; i < rest.size() && i < kBench; ++i) team.bench.push_back(*rest[i]);
    team.park = parkHitFactor(db.club(bats[0]->team, latest).bpf, 1);
    setDefense(db, team, bats[0]->team);
    team.pitchers.push_back(*starters[0]);
    for (size_t i = 0; i < relievers.size() && i < 3; ++i) team.pitchers.push_back(*relievers[i]);
    return team;
}

Matchup::Matchup(const Team& away, const Team& home) : teams_{&away, &home} {
    for (int side = 0; side < 2; ++side) {
        // The staff `side` bats against, plus an average bullpen to finish up.
        std::vector<Player> staff = teams_[1 - side]->pitchers;
        staff.push_back(bullpen_);
        for (const Player& pitcher : staff) {
            std::array<EventTable, kRoster> row;
            for (size_t b = 0; b < 9 + teams_[side]->bench.size(); ++b)
                row[b] = EventTable(matchup(batterFor(side, static_cast<int>(b)), pitcher, home.park));
            tables_[side].push_back(row);
            limits_[side].push_back(battersPerGame(pitcher));
        }
        limits_[side].back() = 1 << 30;
    }
}

const Player& Matchup::pitcherFor(int side, int index) const {
    const auto& staff = teams_[1 - side]->pitchers;
    return index < static_cast<int>(staff.size()) ? staff[index] : bullpen_;
}

const Player& Matchup::batterFor(int side, int index) const {
    return index < 9 ? teams_[side]->batters[index] : teams_[side]->bench[index - 9];
}

static Player tired(Player p, int batters) {
    const int n = std::min(batters, 20);
    for (int e : {BB, HBP, B1, B2, B3}) p.ratio[e] *= 1 + kTiredHits * n;
    p.ratio[HR] *= 1 + kTiredHomers * n;
    p.ratio[SO] *= 1 - kTiredStrikeouts * n;
    return p;
}

GameResult Matchup::play(Rng& rng, std::ostream* log, std::vector<Play>* plays, Rng* pitches,
                         const Manager* manager) const {
    struct Line { int ab = 0, h = 0, hr = 0, rbi = 0; };
    GameResult game;
    int upNext[2] = {0, 0}, pitcher[2] = {0, 0}, faced[2] = {0, 0};
    std::vector<int> byInning[2];
    int hits[2] = {0, 0};
    Line box[2][9];

    std::vector<std::array<int, 2>> thrown[2];  // pitches and strikes by each pitcher `side` faced

    auto pitcherName = [&](int side) { return pitcherFor(side, pitcher[side]).name; };

    int byHand = manager ? manager->sides : 0, moment = -1;
    std::vector<bool> used[2];  // pitchers who have been in the game
    for (int side = 0; side < 2; ++side) {
        used[side].assign(limits_[side].size(), false);
        used[side][0] = true;
    }
    auto bringIn = [&](int side, int arm) {
        pitcher[side] = arm;
        used[side][arm] = true;
        faced[side] = 0;
        if (log) *log << "  Now pitching: " << pitcherName(side) << "\n";
    };

    // Who fills each lineup spot, as an index for batterFor. Runners and plays
    // are known by their spot, so a substitute simply takes it over.
    std::array<int, 9> at[2];
    for (auto& spots : at)
        for (int b = 0; b < 9; ++b) spots[b] = b;
    double errors[2] = {teams_[0]->errors, teams_[1]->errors};
    bool gone[2][kBench] = {};  // reserves who have come in
    auto enters = [&](int team, int spot, int reserve) {
        const Team& t = *teams_[team];
        const int man = 9 + reserve;
        if (reserve < 0 || reserve >= static_cast<int>(t.bench.size()) || spot < 0 || spot > 8 ||
            gone[team][reserve])
            return false;
        if (!t.gloves.empty())
            errors[team] += t.errorShare[spot] * (t.gloves[man][spot] - t.gloves[at[team][spot]][spot]);
        gone[team][reserve] = true;
        at[team][spot] = man;
        return true;
    };

    bool over = false;
    for (int inning = 1; !over; ++inning) {
        game.innings = inning;
        for (int side = 0; side < 2 && !over; ++side) {
            if (side == 1 && inning >= 9 && game.runs[1] > game.runs[0]) { over = true; break; }
            auto man = [&](int spot) -> const Player& { return batterFor(side, at[side][spot]); };
            int base[3] = {-1, -1, -1};  // lineup index of each runner, -1 if empty
            bool mayRun = false;         // runner on first has not yet decided to go
            int outs = 0;
            const int before = game.runs[side];
            auto record = [&](int kind, int player, const std::string& sequence = "",
                              bool bunt = false, int reserve = -1) {
                if (plays)
                    plays->push_back({kind, inning, side, player, pitcher[side],
                                      {base[0], base[1], base[2]}, outs, {game.runs[0], game.runs[1]}, sequence, moment, bunt, reserve});
            };
            if (log)
                *log << "\n" << (side ? "Bottom " : "Top ") << inning << " - " << teams_[side]->name
                     << " vs " << pitcherName(side) << "\n";

            while (outs < 3 && !over) {
                ++moment;
                const bool batsByHand = byHand >> side & 1, pitchesByHand = byHand >> (1 - side) & 1;
                if (!pitchesByHand && faced[side] >= limits_[side][pitcher[side]]) {
                    // The next man up. The bullpen at the end never runs out.
                    int arm = 0;
                    while (arm + 1 < static_cast<int>(used[side].size()) && used[side][arm]) ++arm;
                    bringIn(side, arm);
                }
                Call call;
                if (byHand)
                    call = manager->decide({moment, inning, side, upNext[side], pitcher[side], faced[side],
                                            {base[0], base[1], base[2]}, outs, {game.runs[0], game.runs[1]}});
                if (call.what == Call::HAND_OVER) {
                    byHand = 0;
                    continue;
                }
                if (call.what == Call::NEW_PITCHER && pitchesByHand && call.arg >= 0 &&
                    call.arg < static_cast<int>(used[side].size()) && !used[side][call.arg]) {
                    bringIn(side, call.arg);
                    continue;
                }
                if (call.what == Call::PINCH_HITTER && batsByHand && enters(side, upNext[side], call.arg)) {
                    record(PINCH_HIT, upNext[side], "", false, call.arg);
                    continue;
                }
                if (call.what == Call::PINCH_RUNNER && batsByHand && call.arg >= 0 && call.arg < 3 * kBench) {
                    const int spot = base[call.arg / kBench];
                    if (enters(side, spot, call.arg % kBench)) {
                        record(PINCH_RUN, spot, "", false, call.arg % kBench);
                        continue;
                    }
                }
                if (call.what == Call::FIELDER && pitchesByHand && call.arg >= 0 &&
                    enters(1 - side, call.arg / kBench, call.arg % kBench)) {
                    record(NEW_FIELDER, call.arg / kBench, "", false, call.arg % kBench);
                    continue;
                }
                if (call.what == Call::STEAL_BASE && batsByHand && (call.arg == 0 || call.arg == 1) &&
                    base[call.arg] >= 0 && base[call.arg + 1] < 0) {
                    const int thief = base[call.arg];
                    const bool safe = rng.chance(stealChance(man(thief), call.arg));
                    base[call.arg] = -1;
                    if (safe) base[call.arg + 1] = thief;
                    else ++outs;
                    mayRun = false;
                    record(safe ? STEAL : CAUGHT, thief);
                    continue;
                }
                if (!batsByHand && mayRun && base[0] >= 0 && base[1] < 0) {
                    const Player& runner = man(base[0]);
                    if (rng.chance(runner.stealAttempt)) {
                        const bool safe = rng.chance(runner.stealSuccess);
                        if (log)
                            *log << "  " << runner.name << (safe ? " steals second" : " is caught stealing") << "\n";
                        const int thief = base[0];
                        if (safe) base[1] = thief;
                        else ++outs;
                        base[0] = -1;
                        record(safe ? STEAL : CAUGHT, thief);
                        if (outs == 3) break;
                    }
                }
                mayRun = false;
                if ((base[0] >= 0 || base[1] >= 0 || base[2] >= 0) && rng.chance(kWildPitch)) {
                    const bool scores = base[2] >= 0;
                    base[2] = base[1];
                    base[1] = base[0];
                    base[0] = -1;
                    game.runs[side] += scores;
                    record(WILD_PITCH, upNext[side]);
                    if (log)
                        *log << "  Wild pitch, runners move up"
                             << (scores ? "  ** 1 run scores, " + std::to_string(game.runs[0]) + "-" +
                                              std::to_string(game.runs[1])
                                        : "")
                             << "\n";
                    if (side == 1 && inning >= 9 && game.runs[1] > game.runs[0]) {
                        over = true;
                        if (log) *log << "  WALK-OFF!\n";
                        break;
                    }
                    if (byHand) continue;  // things have changed, so ask again
                }

                const int batter = upNext[side];
                upNext[side] = (batter + 1) % 9;
                ++faced[side];
                const bool walked = call.what == Call::WALK_HIM && pitchesByHand;
                const bool bunts = !walked && call.what == Call::BUNT && batsByHand && outs < 2 &&
                                   (base[0] >= 0 || base[1] >= 0 || base[2] >= 0);
                const int extra = pitchesByHand ? faced[side] - limits_[side][pitcher[side]] : 0;
                Event event;
                if (walked) event = BB;
                else if (extra <= 0) event = tables_[side][pitcher[side]][at[side][batter]].roll(rng);
                else event = EventTable(matchup(man(batter), tired(pitcherFor(side, pitcher[side]), extra),
                                                teams_[1]->park)).roll(rng);
                std::string sequence;
                if (bunts) event = OUT;  // at least, the ball is in play
                if (pitches && !walked) {
                    const Player& arm = pitcherFor(side, pitcher[side]);
                    sequence = PitchModel(matchup(man(batter), extra > 0 ? tired(arm, extra) : arm,
                                                  teams_[1]->park)).draw(event, *pitches);
                    if (static_cast<int>(thrown[side].size()) <= pitcher[side]) thrown[side].resize(pitcher[side] + 1);
                    auto& count = thrown[side][pitcher[side]];
                    count[0] += static_cast<int>(sequence.size());
                    count[1] += static_cast<int>(std::count_if(sequence.begin(), sequence.end(),
                                                               [](char c) { return c != 'B' && c != 'H'; }));
                }
                int scored = 0;
                const char* note = "";
                int kind = walked ? static_cast<int>(INTENTIONAL_WALK) : event;

                if (bunts) {
                    const bool squeeze = base[2] >= 0;
                    const double works = squeeze ? kSqueezeWorks : kBuntWorks;
                    const double loses = squeeze ? kSqueezeLosesRunner : kBuntLosesRunner;
                    const double u = rng.uniform();
                    if (u < kBuntHit + works) {  // everyone moves up one
                        scored += base[2] >= 0;
                        base[2] = base[1];
                        base[1] = base[0];
                        base[0] = -1;
                        if (u < kBuntHit) {
                            event = B1;
                            kind = B1;
                            base[0] = batter;
                        } else {
                            kind = SACRIFICE;
                            ++outs;
                        }
                    } else {
                        ++outs;
                        if (u < kBuntHit + works + loses) {
                            kind = FORCED;
                            base[base[2] >= 0 ? 2 : base[1] >= 0 ? 1 : 0] = -1;
                            if (base[0] >= 0) {
                                if (base[1] >= 0) base[2] = base[1];
                                base[1] = base[0];
                            }
                            base[0] = batter;
                        }
                    }
                } else switch (event) {
                case HR:
                    for (int& r : base) { scored += r >= 0; r = -1; }
                    ++scored;
                    break;
                case B3:
                    for (int& r : base) { scored += r >= 0; r = -1; }
                    base[2] = batter;
                    break;
                case B2:
                    scored += (base[2] >= 0) + (base[1] >= 0);
                    base[2] = -1;
                    if (base[0] >= 0) {
                        if (rng.chance(kDoubleScoresFromFirst)) ++scored;
                        else base[2] = base[0];
                    }
                    base[1] = batter;
                    base[0] = -1;
                    break;
                case B1:
                    scored += base[2] >= 0;
                    base[2] = -1;
                    if (base[1] >= 0) {
                        if (rng.chance(kSingleScoresFromSecond)) ++scored;
                        else base[2] = base[1];
                    }
                    base[1] = -1;
                    if (base[0] >= 0) {
                        if (base[2] < 0 && rng.chance(kSingleFirstToThird)) base[2] = base[0];
                        else base[1] = base[0];
                    }
                    base[0] = batter;
                    mayRun = true;
                    break;
                case BB:
                case HBP:
                    if (base[0] >= 0) {
                        if (base[1] >= 0) {
                            scored += base[2] >= 0;
                            base[2] = base[1];
                        }
                        base[1] = base[0];
                    }
                    base[0] = batter;
                    mayRun = true;
                    break;
                case SO:
                    ++outs;
                    break;
                default:  // OUT: a ball in play
                    if (rng.chance(kErrorOnOut * errors[1 - side])) {  // everyone moves up one
                        note = " - no, reaches on an error";
                        kind = ERROR;
                        scored += base[2] >= 0;
                        base[2] = base[1];
                        base[1] = base[0];
                        base[0] = batter;
                        mayRun = true;
                    } else if (outs < 2) {
                        ++outs;
                        if (base[0] >= 0 && rng.chance(kDoublePlay)) {
                            note = " - double play";
                            kind = DOUBLE_PLAY;
                            ++outs;
                            base[0] = -1;
                            if (outs == 3) break;
                            scored += base[2] >= 0;
                            base[2] = base[1];
                            base[1] = -1;
                        } else {
                            if (base[2] >= 0 && rng.chance(kOutScoresFromThird)) {
                                ++scored;
                                base[2] = -1;
                            }
                            if (base[1] >= 0 && base[2] < 0 && rng.chance(kOutAdvancesSecond)) {
                                base[2] = base[1];
                                base[1] = -1;
                            }
                            if (base[0] >= 0 && base[1] < 0 && rng.chance(kOutAdvancesFirst)) {
                                base[1] = base[0];
                                base[0] = -1;
                            }
                        }
                    } else {
                        ++outs;
                    }
                }

                // A walk-off ends on the winning run unless the ball left the park.
                const int needed = game.runs[0] - game.runs[1] + 1;
                if (side == 1 && inning >= 9 && scored >= needed) {
                    if (event != HR) scored = needed;
                    over = true;
                }
                game.runs[side] += scored;
                record(kind, batter, sequence, bunts);

                if (log) {
                    const bool hit = event >= B1;
                    Line& line = box[side][batter];
                    line.ab += event != BB && event != HBP;
                    line.h += hit;
                    line.hr += event == HR;
                    line.rbi += scored;
                    hits[side] += hit;
                    *log << "  " << man(batter).name << " " << kCall[event] << note;
                    if (pitches) *log << "  [" << sequence << "]";
                    if (scored)
                        *log << "  ** " << scored << (scored == 1 ? " run scores" : " runs score") << ", "
                             << game.runs[0] << "-" << game.runs[1];
                    *log << "\n";
                    if (over) *log << "  WALK-OFF!\n";
                }
            }
            byInning[side].push_back(game.runs[side] - before);
        }
        if (inning >= 9 && game.runs[0] != game.runs[1]) over = true;
    }

    if (log) {
        const int width = static_cast<int>(std::max(teams_[0]->name.size(), teams_[1]->name.size())) + 2;
        *log << "\n" << std::string(width, ' ');
        for (int i = 1; i <= game.innings; ++i) *log << std::setw(3) << i;
        *log << "  |  R  H\n";
        for (int side = 0; side < 2; ++side) {
            *log << std::left << std::setw(width) << teams_[side]->name << std::right;
            for (int i = 0; i < game.innings; ++i) {
                if (i < static_cast<int>(byInning[side].size())) *log << std::setw(3) << byInning[side][i];
                else *log << "  x";
            }
            *log << "  |" << std::setw(3) << game.runs[side] << std::setw(3) << hits[side] << "\n";
        }
        for (int side = 0; side < 2; ++side) {
            *log << "\n" << std::left << std::setw(26) << teams_[side]->name << std::right << " AB  H HR RBI\n";
            for (int b = 0; b < 9; ++b) {
                const Line& l = box[side][b];
                *log << "  " << std::left << std::setw(24) << teams_[side]->batters[b].name << std::right
                     << std::setw(3) << l.ab << std::setw(3) << l.h << std::setw(3) << l.hr << std::setw(4)
                     << l.rbi << "\n";
            }
            for (size_t i = 0; i < thrown[1 - side].size(); ++i)
                *log << (i ? ", " : "  Pitches: ") << pitcherFor(1 - side, static_cast<int>(i)).name << " "
                     << thrown[1 - side][i][0] << " (" << thrown[1 - side][i][1] << " strikes)";
            if (pitches) *log << "\n";
        }
    }
    return game;
}

GamesResult simulateGames(const Team& away, const Team& home, uint64_t games, uint64_t seed) {
    const Matchup m(away, home);
    std::vector<GamesResult> parts(kChunks);
    parallelChunks(games, seed, [&](int chunk, uint64_t n, Rng& rng) {
        GamesResult r;
        r.scores.assign(32 * 32, 0);
        for (uint64_t i = 0; i < n; ++i) {
            const GameResult g = m.play(rng);
            ++r.wins[g.runs[1] > g.runs[0]];
            r.runs[0] += g.runs[0];
            r.runs[1] += g.runs[1];
            r.extras += g.innings > 9;
            r.shutouts += !g.runs[0] || !g.runs[1];
            ++r.scores[std::min(g.runs[0], 31) * 32 + std::min(g.runs[1], 31)];
        }
        parts[chunk] = r;
    });
    GamesResult out;
    out.games = games;
    out.scores.assign(32 * 32, 0);
    for (const auto& p : parts) {
        out.extras += p.extras;
        out.shutouts += p.shutouts;
        for (int s = 0; s < 2; ++s) {
            out.wins[s] += p.wins[s];
            out.runs[s] += p.runs[s];
        }
        for (size_t i = 0; i < out.scores.size(); ++i) out.scores[i] += p.scores[i];
    }
    return out;
}
