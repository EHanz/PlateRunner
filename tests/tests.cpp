#include <cmath>
#include <cstdlib>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>

#include "Pitches.h"
#include "Sim.h"
#include "Stats.h"

static int failures = 0;
#define CHECK(cond) \
    do { if (!(cond)) { ++failures; std::cout << "FAIL line " << __LINE__ << ": " #cond "\n"; } } while (0)

template <class F>
static bool throws(F f) {
    try { f(); } catch (const std::runtime_error&) { return true; }
    return false;
}

static bool near(double a, double b, double tolerance) {
    if (std::fabs(a - b) <= tolerance) return true;
    std::cout << "  got " << a << ", wanted " << b << " +/- " << tolerance << "\n";
    return false;
}

static Team averageTeam() {
    Team t;
    t.name = "Average";
    t.batters.assign(9, averagePlayer(Kind::Batter, "Batter"));
    t.pitchers.assign(1, averagePlayer(Kind::Pitcher, "Pitcher"));
    return t;
}

static void testImport() {
    // The oddities of a baseball-reference export: notice line, byte order
    // mark, handedness marks, accents, traded players, repeated headers, and
    // unranked summary rows. The stat lines are made up.
    std::istringstream in(
        "\xEF\xBB\xBF--- Please credit the source\n"
        "Rk,Player,Age,Team,Lg,WAR,G,PA,AB,R,H,2B,3B,HR,RBI,SB,CS,BB,SO,HBP,SH,SF,Player-additional\n"
        "1,Jos\xC3\xA9 Test#,30,AAA,AL,5,150,600,540,90,150,30,5,25,80,20,5,50,100,5,1,4,testjo01\n"
        "2,Traded Guy*,28,2TM,AL,1,100,400,360,40,90,20,1,10,40,2,1,35,90,3,0,2,tradegu01\n"
        "2,Traded Guy*,28,AAA,AL,1,60,250,225,25,60,12,1,7,25,1,1,22,55,2,0,1,tradegu01\n"
        "2,Traded Guy*,28,BBB,AL,0,40,150,135,15,30,8,0,3,15,1,0,13,35,1,0,1,tradegu01\n"
        "Rk,Player,Age,Team,Lg,WAR,G,PA,AB,R,H,2B,3B,HR,RBI,SB,CS,BB,SO,HBP,SH,SF,Player-additional\r\n"
        "3,\"Smith, Jr.\",25,BBB,AL,1,100,300,270,30,70,10,1,5,30,,,25,60,3,0,2,smith01\r\n"
        ",League Average,,,,,,400,360,40,90,20,1,10,40,2,1,35,90,3,0,2,\n");
    Database db;
    db.load(in, "2031-batting.csv");
    CHECK(db.players().size() == 3);
    const Player& jose = db.find("jose test 2031");
    CHECK(jose.year == 2031 && jose.pa == 600 && jose.team == "AAA");
    CHECK(jose.counts[B1] == 90 && jose.counts[OUT] == 295);
    CHECK(db.find("traded guy").team == "2TM");
    CHECK(db.find("smith").pa == 300);
    CHECK(throws([&] { db.find("nobody"); }));
    CHECK(throws([&] { db.find("t"); }));  // ambiguous
    CHECK(throws([&] { db.find("jose test", Kind::Pitcher); }));

    // The same season again adds nobody, but another year or club does.
    const std::string head = "Player,Team,Lg,G,PA,AB,H,2B,3B,HR,BB,SO,Player-additional\n";
    std::istringstream again(head + "Jose Test,AAA,AL,150,600,540,150,30,5,25,50,100,testjo01\n");
    db.load(again, "2031-batting-copy.csv");
    CHECK(db.players().size() == 3);
    std::istringstream older(head + "Jose Test,AAA,AL,150,600,540,150,30,5,25,50,100,testjo01\n"
                                    "Jose Test,BBB,AL,20,80,70,20,3,0,2,8,12,testjo01\n");
    Database other;
    other.load(older, "2030-batting.csv");
    CHECK(other.players().size() == 2);

    std::istringstream bad("Rk,Player,WAR\n1,Someone,3\n");
    CHECK(throws([&] { db.load(bad, "bad.csv"); }));
    std::istringstream impossible("Player,PA,AB,H,2B,3B,HR,BB,SO\nX,10,10,2,3,0,0,0,1\n");
    db.load(impossible, "bad.csv");  // skipped with a note
    CHECK(db.players().size() == 3);
}

static void testMatchup() {
    const Player bat = averagePlayer(Kind::Batter, "b"), pit = averagePlayer(Kind::Pitcher, "p");
    const Rates base = baseRates(), r = matchup(bat, pit);
    for (int e = 0; e < NUM_EVENTS; ++e) CHECK(near(r[e], base[e], 1e-12));

    const EventTable table(base);
    Rng rng(7);
    double seen[NUM_EVENTS] = {};
    const int n = 2000000;
    for (int i = 0; i < n; ++i) ++seen[table.roll(rng)];
    for (int e = 0; e < NUM_EVENTS; ++e) CHECK(near(seen[e] / n, base[e], 0.002));
}

static void testDuel() {
    const Player bat = averagePlayer(Kind::Batter, "b"), pit = averagePlayer(Kind::Pitcher, "p");
    const DuelResult same = duel(bat, bat, 100000, 50, 1);
    CHECK(near(double(same.wins[0]) / (same.wins[0] + same.wins[1]), 0.5, 0.01));
    CHECK(near(duel(bat, pit, 100000, 50, 1).wins[0] / 1e5, 0.5, 0.03));

    Player slugger = bat, ace = pit;
    slugger.ratio[HR] = 3;
    ace.ratio[SO] = 1.6;
    CHECK(duel(slugger, bat, 20000, 50, 1).wins[0] > 13000);
    CHECK(duel(ace, pit, 20000, 50, 1).wins[0] > 11000);
    double average = 0;
    for (int e = 0; e < NUM_EVENTS; ++e) average += baseRates()[e] * eventRuns(static_cast<Event>(e));
    CHECK(near(average, 0, 1e-9) && eventRuns(HR) > 1 && eventRuns(SO) < 0);

    // Swapping the order must not change who is favoured.
    const DuelResult ab = duel(slugger, ace, 20000, 50, 1), ba = duel(ace, slugger, 20000, 50, 1);
    CHECK(ab.wins[0] == ba.wins[1] && ab.wins[1] == ba.wins[0]);
    CHECK(ab.wins[0] + ab.wins[1] + ab.ties == 20000);
}

static void testGames() {
    const Team a = averageTeam(), b = averageTeam();
    const GamesResult r = simulateGames(a, b, 200000, 1);
    CHECK(r.wins[0] + r.wins[1] == r.games);
    CHECK(near(r.wins[1] / 2e5, 0.5, 0.01));
    // MLB 2024: 21,343 runs in 4,858 team games = 4.39.
    CHECK(near((r.runs[0] + r.runs[1]) / 4e5, 4.39, 0.15));

    const GamesResult again = simulateGames(a, b, 200000, 1);
    CHECK(again.scores == r.scores);

    // Neighbouring seeds are separate simulations, not nearly the same one.
    const GamesResult one = simulateGames(a, b, 6400, 1), two = simulateGames(a, b, 6400, 2);
    int apart = 0;
    for (size_t i = 0; i < one.scores.size(); ++i)
        apart += std::abs(static_cast<int>(one.scores[i]) - static_cast<int>(two.scores[i]));
    CHECK(apart > 500);

    // Printing a game must not change it.
    const Matchup m(a, b);
    for (uint64_t seed = 0; seed < 500; ++seed) {
        Rng quiet(seed), loud(seed);
        std::ostringstream log;
        std::vector<Play> plays;
        const GameResult x = m.play(quiet), y = m.play(loud, &log, &plays);
        CHECK(plays.back().runs[0] == x.runs[0] && plays.back().runs[1] == x.runs[1]);
        for (const Play& p : plays) CHECK(p.outs >= 0 && p.outs <= 3 && p.player >= 0 && p.player < 9);
        CHECK(x.runs[0] == y.runs[0] && x.runs[1] == y.runs[1] && x.runs[0] != x.runs[1]);
        CHECK(x.innings >= 9);
    }
}

// Skill estimates blend seasons, remove the home park, and rate errors.
static void testSkills() {
    const std::string bat = "Player,Team,Lg,PA,AB,H,2B,3B,HR,BB,SO,Player-additional\n";
    const std::string row = ",HIP,X,600,540,180,30,3,40,60,100,";
    std::istringstream now(bat + "A" + row + "a\nB" + row + "b\n");
    std::istringstream before(bat + "B,HIP,X,600,540,110,15,1,5,60,100,b\n");
    std::istringstream parks("Team,Club,BPF\nHIP,High Park,120\n");
    Database db;
    db.load(now, "2031-batting.csv");
    const double noPark = db.find("A 2031").ratio[HR];
    CHECK(near(db.find("B 2031").ratio[HR], noPark, 1e-9));
    db.load(before, "2030-batting.csv");
    CHECK(db.find("B 2031").ratio[HR] < noPark);  // a weak 2030 counts against B
    CHECK(near(db.find("A 2031").ratio[HR], noPark, 1e-9));
    db.load(parks, "2031-clubs.csv");
    CHECK(db.find("A 2031").ratio[HR] < noPark);
    CHECK(db.club("HIP", 2031).name == "High Park" && db.club("HIP", 1999).bpf == 100);
    std::istringstream badPark("Team,Club,BPF\nHIP,High Park,1.2\n");
    CHECK(throws([&] { db.load(badPark, "2031-clubs.csv"); }));

    std::istringstream gloves("Player,Team,Lg,Pos,G,PO,A,E,DP,Player-additional\n"
                              "A,HIP,X,SS,150,200,400,30,80,a\nB,HIP,X,SS,150,200,400,10,80,b\n");
    db.load(gloves, "2031-fielding.csv");
    CHECK(near(db.errorRatio(db.find("A 2031"), "SS"), 1 + 0.5 * 150 / 225, 1e-9));
    CHECK(db.errorRatio(db.find("B 2031"), "SS") < 1 && db.errorRatio(db.find("B 2031"), "C") == 1);
    CHECK(db.gamesAt(db.find("A 2031"), "SS") == 150);

    Team clumsy = averageTeam(), sure = averageTeam();
    clumsy.errors = 3;
    CHECK(simulateGames(clumsy, sure, 50000, 1).wins[1] > 26000);
}

static void testShippedData() {
    Database db;
    db.loadDirectory("data");
    const Player& judge = db.find("Aaron Judge 2024");
    CHECK(judge.counts[HR] == 58 && judge.ratio[HR] > 2);
    CHECK(judge.hand == 'R' && db.find("Juan Soto 2024").hand == 'L');
    const Player& ruth = db.find("Babe Ruth 1927");
    CHECK(ruth.counts[HR] == 60);
    // Still the best home run hitter loaded, but at a believable rate.
    const double hr = matchup(ruth, averagePlayer(Kind::Pitcher, "p"))[HR];
    CHECK(hr > 0.07 && hr < 0.12);
    // Homers allowed barely repeat, strikeouts do: only one stays extreme.
    const Player& pedro = db.find("Pedro Martinez 2000");
    CHECK(pedro.ratio[SO] > 1.5 && pedro.ratio[HR] > 0.6 && pedro.ratio[HR] < 1);

    // Lineups have one player per position, and Coors Field inflates offense.
    const Team rockies = loadTeam(db, "COL 2000"), padres = loadTeam(db, "SDP 2000");
    std::multiset<std::string> spots(rockies.positions.begin(), rockies.positions.end());
    CHECK((spots == std::multiset<std::string>{"C", "1B", "2B", "3B", "SS", "OF", "OF", "OF", "DH"}));
    // A star who moved around the field still starts.
    bool betts = false;
    for (const auto& p : loadTeam(db, "LAD 2024").batters) betts |= p.name == "Mookie Betts";
    CHECK(betts);
    CHECK(rockies.park > 1.1 && padres.park < 1);
    for (const auto& p : rockies.batters)
        if (p.name == "Todd Helton") CHECK(rockies.positions[&p - rockies.batters.data()] == "1B");
    // No strikeouts were recorded for this league's batters: treat as average.
    CHECK(db.find("Oscar Charleston 1927", Kind::Batter).ratio[SO] == 1.0);
    for (const Player& p : db.players())
        for (double r : p.ratio) CHECK(std::isfinite(r) && r >= 0);
    CHECK(db.find("Bob Gibson 1968").kind == Kind::Pitcher);
    CHECK(db.find("Nolan Ryan 1973", Kind::Pitcher).team == "CAL");
    // Stars from other seasons are measured against their whole league and
    // never make up a club.
    CHECK(db.find("Mickey Mantle 1956").counts[HR] == 52);
    CHECK(!db.find("Mickey Mantle 1956").wholeSeason && db.find("Aaron Judge 2024").wholeSeason);
    CHECK(near(db.find("Mickey Mantle 1956").leagueRates[HR], 1075.0 / 48000, 0.002));
    CHECK(throws([&] { loadTeam(db, "NYY 1956"); }) && loadTeam(db, "NYY").name == "NYY 2024");
    CHECK(db.find("Rickey Henderson 1985").team == "NYY");
    CHECK(loadTeam(db, "CIN 1975").batters.size() == 9 && loadTeam(db, "KCR 1985").batters.size() == 9);
    const Team legends = loadTeam(db, "teams/legends.txt"), moderns = loadTeam(db, "teams/moderns.txt");
    CHECK(legends.batters.size() == 9 && moderns.batters.size() == 9);
    CHECK(legends.bench.size() == kBench && moderns.bench.size() == kBench);
    // The bench holds the club's other hitters, one a catcher and none a pitcher.
    const Team yankees = loadTeam(db, "NYY 1927");
    CHECK(yankees.bench.size() == kBench && yankees.gloves.size() == size_t(kRoster));
    bool catcher = false;
    for (const Player& p : yankees.bench) {
        catcher |= db.gamesAt(p, "C") >= 10;
        CHECK(p.team == "NYY" && p.name != "Waite Hoyt" && p.name != "Herb Pennock");
        for (const Player& q : yankees.batters) CHECK(p.id != q.id);
    }
    CHECK(catcher);
    CHECK(loadTeam(db, "nyy 1927").batters.size() == 9);
    CHECK(throws([&] { loadTeam(db, "XXX 2024"); }));
    CHECK(throws([&] { loadTeam(db, "2TM 2024"); }) && throws([&] { loadTeam(db, "2tm"); }));
    // Two pitchers are called Luis Castillo; one man who bats and pitches is fine.
    CHECK(throws([&] { db.find("Luis Castillo", Kind::Pitcher); }));
    CHECK(db.find("id:castilu02", Kind::Pitcher).name == "Luis Castillo");
    CHECK(db.find("Shohei Ohtani").name == "Shohei Ohtani");
    // Exact ids, positions set by hand, and what players are worth.
    CHECK(db.find("id:judgeaa01 2023").name == "Aaron Judge" && db.find("id:judgeaa01 2023").year == 2023);
    CHECK(throws([&] { db.find("id:judge"); }));
    std::string nine = "DH: Mike Piazza 2000\nC: Johnny Bench 1968\n1B: Lou Gehrig 1927\n2B: Jose Altuve 2022\n"
                       "3B: Ron Santo 1966\nSS: Derek Jeter 2000\nOF: Babe Ruth 1927\nOF: Aaron Judge 2024\n";
    std::istringstream placed(nine + "OF: Juan Soto 2024\npit: Tarik Skubal 2024\n");
    const Team team = parseTeam(db, placed, "placed");
    CHECK(team.positions[0] == "DH" && team.positions[1] == "C" && team.errors > 0.3 && team.errors < 2);
    std::istringstream twoCatchers(nine + "C: Mike Piazza 1999\npit: Tarik Skubal 2024\n");
    CHECK(throws([&] { parseTeam(db, twoCatchers, "two"); }));
    std::istringstream mixed(nine + "bat: Juan Soto 2024\npit: Tarik Skubal 2024\n");
    CHECK(throws([&] { parseTeam(db, mixed, "mixed"); }));
    std::string crowd = nine + "OF: Juan Soto 2024\npit: Tarik Skubal 2024\n";
    for (int i = 0; i <= kBench; ++i) crowd += "bench: Yogi Berra 1956\n";
    std::istringstream crowded(crowd);
    CHECK(throws([&] { parseTeam(db, crowded, "crowded"); }));
    CHECK(near(runsPerGame(averagePlayer(Kind::Batter, "b")), 0, 1e-9));
    CHECK(runsPerGame(judge) > 0.4 && runsPerGame(pedro) > 1);

    std::istringstream shortTeam("name: Short\nbat: Aaron Judge\npit: Tarik Skubal\n");
    CHECK(throws([&] { parseTeam(db, shortTeam, "short"); }));
}

// Follows a pitch sequence and checks that it is legal and ends in `result`.
static bool legal(const std::string& pitches, Event result) {
    int balls = 0, strikes = 0;
    for (size_t i = 0; i < pitches.size(); ++i) {
        const bool last = i + 1 == pitches.size();
        switch (pitches[i]) {
        case 'B': ++balls; break;
        case 'C': case 'S': ++strikes; break;
        case 'F': strikes += strikes < 2; break;
        case 'X': return last && result != SO && result != BB && result != HBP;
        case 'H': return last && result == HBP;
        default: return false;
        }
        if (balls == 4 || strikes == 3) return last && result == (balls == 4 ? BB : SO);
    }
    return false;
}

static void testPitches() {
    Rng rng(11);
    const Rates base = baseRates();
    const PitchModel average(base);
    CHECK(near(average.chanceOf(SO), base[SO], 0.001) && near(average.chanceOf(BB), base[BB], 0.001));
    EventTable table(base);
    double pitches = 0, balls = 0;
    const int n = 50000;
    for (int i = 0; i < n; ++i) {
        const Event e = table.roll(rng);
        const std::string s = average.draw(e, rng);
        CHECK(legal(s, e));
        pitches += s.size();
        balls += std::count(s.begin(), s.end(), 'B');
    }
    // Real major-league averages are close to 3.9 a batter, 36% of them balls.
    CHECK(near(pitches / n, 3.88, 0.15) && near(balls / pitches, 0.36, 0.03));

    // Results that hardly ever happen still get a sensible at-bat.
    Rates odd{};
    odd[OUT] = 1;
    const PitchModel never(odd);
    odd[OUT] = 0.1;
    odd[SO] = 0.9;
    const PitchModel always(odd);
    for (const PitchModel* m : {&never, &always})
        for (int e = 0; e < NUM_EVENTS; ++e)
            for (int i = 0; i < 200; ++i) CHECK(legal(m->draw(static_cast<Event>(e), rng), static_cast<Event>(e)));

    // Showing the pitches does not change the game.
    const Team a = averageTeam(), b = averageTeam();
    const Matchup m(a, b);
    for (uint64_t seed = 0; seed < 200; ++seed) {
        Rng quiet(seed), loud(seed), extra = pitchRng(seed);
        std::vector<Play> plain, shown;
        m.play(quiet, nullptr, &plain);
        m.play(loud, nullptr, &shown, &extra);
        CHECK(quiet.next() == loud.next() && plain.size() == shown.size());
        for (size_t i = 0; i < shown.size(); ++i) {
            const int k = shown[i].kind;
            CHECK(plain[i].kind == k && plain[i].runs[0] == shown[i].runs[0] && plain[i].pitches.empty());
            if (k == STEAL || k == CAUGHT || k == WILD_PITCH) CHECK(shown[i].pitches.empty());
            else CHECK(legal(shown[i].pitches, k < NUM_EVENTS ? static_cast<Event>(k) : OUT));
        }
    }
}

static void testManager() {
    Team a = averageTeam(), b = averageTeam();
    a.bench.assign(kBench, averagePlayer(Kind::Batter, "Reserve"));
    b.bench.assign(2, averagePlayer(Kind::Batter, "Reserve"));
    const Matchup m(a, b);
    int kinds[NEW_FIELDER + 1] = {}, changes = 0;
    for (uint64_t seed = 0; seed < 400; ++seed) {
        // Handing over at once is the same as never managing.
        Rng r1(seed), r2(seed);
        std::vector<Play> plain, handed;
        m.play(r1, nullptr, &plain);
        const Manager gone{3, [](const Moment&) { return Call{Call::HAND_OVER, 0}; }};
        m.play(r2, nullptr, &handed, nullptr, &gone);
        CHECK(r1.next() == r2.next() && plain.size() == handed.size());

        // Any calls at all, sensible or not, give a legal game.
        Rng dice(seed + 1000), r3(seed);
        std::vector<Moment> moments;
        std::vector<Call> calls;
        const Manager wild{3, [&](const Moment& x) {
            moments.push_back(x);
            calls.push_back({static_cast<Call::What>(dice.next() % 9), static_cast<int>(dice.next() % 6) - 1});
            if (calls.back().what == Call::HAND_OVER) calls.back().what = Call::PLAY_ON;
            return calls.back();
        }};
        std::vector<Play> plays;
        Rng p3 = pitchRng(seed);
        const GameResult g = m.play(r3, nullptr, &plays, &p3, &wild);
        CHECK(g.runs[0] != g.runs[1] && g.innings >= 9);
        for (size_t i = 0; i < moments.size(); ++i) CHECK(moments[i].index == static_cast<int>(i));
        bool came[2][kBench] = {};
        for (size_t i = 0; i < plays.size(); ++i) {
            const Play& p = plays[i];
            ++kinds[p.kind];
            if (p.kind >= PINCH_HIT) {  // a reserve, once only, and nothing else happens
                const int team = p.kind == NEW_FIELDER ? 1 - p.side : p.side;
                CHECK(p.reserve >= 0 && p.reserve < (team ? 2 : kBench) && p.player >= 0 && p.player < 9);
                CHECK(!came[team][p.reserve]);
                came[team][p.reserve] = true;
            } else {
                CHECK(p.reserve == -1);
            }
            CHECK(p.outs <= 3 && p.runs[0] >= 0 && p.moment < static_cast<int>(moments.size()));
            for (int x = 0; x < 3; ++x)
                for (int y = 0; y < x; ++y) CHECK(p.bases[x] < 0 || p.bases[x] != p.bases[y]);
            if (!i || plays[i - 1].inning != p.inning || plays[i - 1].side != p.side) continue;
            const Play& q = plays[i - 1];
            // Everyone is accounted for: on base, in, or out.
            auto on = [](const Play& x) { return (x.bases[0] >= 0) + (x.bases[1] >= 0) + (x.bases[2] >= 0); };
            const bool batted = p.kind != STEAL && p.kind != CAUGHT && p.kind != WILD_PITCH &&
                                p.kind < PINCH_HIT;
            const int scored = p.runs[p.side] - q.runs[p.side];
            const bool last = i + 1 == plays.size();
            if (!last) CHECK(on(q) + batted == on(p) + scored + p.outs - q.outs);
            changes += p.pitcher != q.pitcher;
            if (p.kind == SACRIFICE || p.kind == FORCED) CHECK(p.bunt && p.outs == q.outs + 1);
            CHECK((p.kind == INTENTIONAL_WALK || !batted) == p.pitches.empty());
        }

        // A new call never changes what came before it.
        const int stop = static_cast<int>(moments.size()) / 2;
        Rng r4(seed), p4 = pitchRng(seed);
        std::vector<Play> again;
        const Manager half{3, [&](const Moment& x) { return x.index < stop ? calls[x.index] : Call{}; }};
        m.play(r4, nullptr, &again, &p4, &half);
        for (size_t i = 0; i < plays.size() && plays[i].moment < stop; ++i)
            CHECK(again[i].kind == plays[i].kind && again[i].player == plays[i].player &&
                  again[i].bases == plays[i].bases && again[i].pitches == plays[i].pitches);
    }
    for (int k : {STEAL, CAUGHT, WILD_PITCH, SACRIFICE, FORCED, INTENTIONAL_WALK, PINCH_HIT, PINCH_RUN, NEW_FIELDER})
        CHECK(kinds[k] > 50);
    CHECK(changes > 100);
}

static void testBench() {
    // A reserve bats, runs and fields as himself: a team of outs with one
    // slugger on the bench scores only once he is in.
    Team weak = averageTeam(), other = averageTeam();
    for (Player& p : weak.batters) p.ratio = {1, 1, 0, 0, 0, 0, 0, 0};
    Player slugger = averagePlayer(Kind::Batter, "Slugger");
    slugger.ratio = {0, 0, 0, 0, 0, 0, 0, 1};
    weak.bench.push_back(slugger);
    const Matchup m(weak, other);
    const Manager manager{1, [](const Moment& x) {
        return x.index == 0 ? Call{Call::PINCH_HITTER, 0} : Call{};
    }};
    for (uint64_t seed = 0; seed < 50; ++seed) {
        Rng rng(seed);
        std::vector<Play> plays;
        m.play(rng, nullptr, &plays, nullptr, &manager);
        CHECK(plays[0].kind == PINCH_HIT && plays[0].reserve == 0 && plays[0].player == 0);
        for (const Play& p : plays)
            if (p.side == 0 && p.kind < STEAL) CHECK((p.kind == HR) == (p.player == 0));
    }

    // Fielders who do not know the position make more errors.
    Team home = averageTeam();
    home.positions = {"SS", "C", "1B", "2B", "3B", "OF", "OF", "OF", "DH"};
    home.errorShare.fill(0.125);
    home.bench.assign(kBench, averagePlayer(Kind::Batter, "Reserve"));
    std::array<double, 9> fine, lost;
    fine.fill(1);
    lost.fill(kOutOfPosition);
    home.gloves.assign(9, fine);
    home.gloves.insert(home.gloves.end(), kBench, lost);
    const Matchup f(other, home);
    int errors[2] = {0, 0};
    for (int swap = 0; swap < 2; ++swap) {
        const Manager glove{2, [&](const Moment& x) {
            return swap && x.index < kBench ? Call{Call::FIELDER, x.index * kBench + x.index} : Call{};
        }};
        Rng rng(5);
        for (int i = 0; i < 4000; ++i) {
            std::vector<Play> plays;
            f.play(rng, nullptr, &plays, nullptr, &glove);
            for (const Play& p : plays) errors[swap] += p.side == 0 && p.kind == ERROR;
        }
    }
    CHECK(near(double(errors[1]) / errors[0], 1 + kBench * 0.125 * (kOutOfPosition - 1), 0.15));
}

int main() {
    try {
        testImport();
        testMatchup();
        testDuel();
        testGames();
        testPitches();
        testManager();
        testBench();
        testSkills();
        testShippedData();
    } catch (const std::exception& e) {
        std::cout << "FAIL: unexpected error: " << e.what() << "\n";
        return 1;
    }
    std::cout << (failures ? "Tests failed\n" : "All tests passed\n");
    return failures != 0;
}
