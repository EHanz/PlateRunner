# PlateRunner

Head-to-head baseball simulator in C++. Give it two players, or two teams, from
any era; it plays the matchup out many thousands of times, one plate appearance
at a time, and tells you who comes out on top.

## Quick start

Needs `g++` (C++17) and `make`; there are no other dependencies.

```
make
./platerunner duel "Aaron Judge" "Tarik Skubal"        # batter vs pitcher
./platerunner duel "Babe Ruth" "Shohei Ohtani"         # batter vs batter
./platerunner game teams/legends.txt teams/moderns.txt # 100,000 games
./platerunner play "NYY 1927" "LAD 2024"               # one game, play-by-play
./platerunner players judge                            # search players
./platerunner                                          # interactive prompt
```

Options: `--sims N`, `--pa N` (plate appearances per duel), `--seed N` (repeat an
exact result), `--data DIR`. `make test` runs the tests.

Add a year to pick a season (`"Derek Jeter 2000"`), and `bat:` or `pit:` to pick
a role. Without a year you get the player's latest loaded season.

## Watch it in a browser

Open `web/platerunner.html` in any browser: pick two teams and watch the game in
old-school pixel graphics. It is one file with nothing to install.

The **Draft teams** tab lets you build a roster instead: take turns with the
computer, or a friend on the same screen, filling every position from any era,
then play the two teams against each other or against any club. The number beside
each player is how many runs per game better than average he is in his role.

The **Player duel** tab is the terminal's `duel` command with pictures. A batter
and a pitcher face each other; two batters or two pitchers take turns against
average opposition. Every result is worth runs, and the higher total wins.

The **Players** tab lists every player season with at least 100 plate appearances
or batters faced. Search, filter and sort it, open a player to see his stats and
seasons, and send him into a duel. The duel screen shows a card for each player.

The **Playoffs** tab runs a bracket of two, four or eight teams in series of up to
seven games. Enter any club or your drafted team, watch the games you care about
and simulate the rest.

The **Trophies** tab keeps your titles, badges, best drafted teams and biggest
upsets. They are saved in the browser, or in your own private storage when the
page runs as a Claude artifact.

It runs the same C++ engine, compiled to JavaScript. After changing the engine,
the stats, the teams or `web/page.html`, rebuild it with `make web`, which needs
[Emscripten](https://emscripten.org).

## Adding stats from baseball-reference.com

The 1927, 1968, 1975, 1985, 2000 and 2024 seasons are included, each with the
two seasons before it. Clubs can be picked from those seasons.

The `data/careers-*.csv` files add the careers of about 1,600 stars from every
other season back to 1871, for duels, drafts and team files: Hall of Famers,
MVPs, Cy Young winners, Rookies of the Year, players with two or more All-Star
seasons, and the best from before the first All-Star Game. They hold seasons of
at least 100 plate appearances or batters faced, and each league's real totals,
so that a star is still compared with his whole league.

To add another full season:

1. Open that season's **Standard Batting** or **Standard Pitching** page.
2. Above the player table choose *Share & Export > Get table as CSV*.
3. Save the text as `data/YEAR-batting.csv` or `data/YEAR-pitching.csv`.

The year comes from the start of the file name. PlateRunner does not download
pages itself. This has not been tried on a real export yet.

Two more files per season are optional: `YEAR-fielding.csv` (games and errors by
position) and `YEAR-clubs.csv` (club names and park factors). They come from the
Lahman database. Without them a club fields its nine busiest hitters, with
average fielders and a neutral park.

## Building a team

Copy a file in `teams/`: nine `bat:` lines in batting order, then `pit:` lines
with the starter first. A real club such as `"NYY 1927"` also works; it uses the
regulars at each position plus a designated hitter, the busiest starter and
three relievers. A hitter traded mid-season can appear for a club he played 40
games for; a traded pitcher can only be named in a team file.

Add up to four `bench:` lines for reserves. A real club's bench is its busiest
other hitters, one of them a catcher if it has a spare; a few small 1920s rosters
have fewer than four, or none.

To choose who plays where, use positions in place of `bat:` for all nine: `C:`,
`1B:`, `2B:`, `3B:`, `SS:`, three `OF:` and `DH:`. If two players share a name,
use the id from the stats file, as in `bat: id:judgeaa01 2024`.

Games are played in the home club's park. Teams from a file play in a neutral
one unless you add a line such as `park: COL 2000`.

## How it works

- Each player's rates (strikeout, walk, single, homer...) are compared with
  their own league, over that season and the two before it when loaded, with the
  recent season counting most. So "Babe Ruth 1927" also remembers 1925 and 1926.
- Each stat is trusted according to how well it repeats: strikeouts a lot,
  doubles and homers allowed much less. Home parks are corrected for, and rates
  are adjusted for how common each event was in the player's era.
- Batter and pitcher are combined with the log5 method, on top of 2024 rates.
- Duels are scored by run value. Two batters each face average pitching; a
  batter facing a pitcher wins by beating what an average batter would do.
- Games track runners, steals, errors, double plays, wild pitches, pitching
  changes, extra innings and walk-offs. Two average teams score 4.24 runs
  each; real 2024 teams averaged 4.39.

- Error-prone fielders make more errors. Fielding range is not modelled: putouts
  and assists turned out to say almost nothing about hits prevented.

Pitches are filled in after the result of each at-bat is known, so they never
change a result or anybody's odds. A count-by-count model of balls, strikes,
fouls and contact is bent to fit each batter and pitcher's strikeouts and walks,
then a sequence is drawn from those that end in the known result. The baseline
is a rough approximation of recent major-league pitches, and where each pitch
crosses the plate is only for show.

### Managing a team

In the browser, choose who you manage before you press Play ball, or press
Manage in the playoffs. The game stops at key moments, or at every batter if you
prefer, and lets you steal second or third, bunt, walk a batter on purpose,
change pitchers or use your bench. Your team does none of these unless you say so, and a pitcher
left in past a usual outing gives up more hits and homers with each batter.

A team has up to four reserves who can pinch hit, pinch run or take over in the
field. Whoever they replace is out of the game. A reserve fielding a position he
played fewer than 10 times that season makes more errors. Pinch runners only
matter for steals. Left- and right-handed matchups are not part of the
simulation, so judge a pinch hitter by his numbers. The computer does not use
its bench.

A managed game is its seed plus the list of your calls, replayed from the first
pitch each time, so nothing that has already happened can change. Steal chances
come from each runner's own record. Bunt results and how fast pitchers tire are
rough estimates. The win odds shown are for the computer managing both sides.

### How accurate is it?

Asked to predict hitters and pitchers one season ahead (the last season of each
era from the one before it), the typical miss in wOBA, an all-in-one hitting
stat, is .032 for hitters and .025 for pitchers. Assuming everyone is average
misses by .042 and .027.

Not modelled: fielding range, platoon splits, home-field advantage, injuries.

## Data credit

The files in `data/` are derived from the Lahman Baseball Database, copyright
Sean Lahman (via the `Lahman` R package 14.0-0), rearranged into
baseball-reference's column layout. They remain under that database's terms,
not this repository's MIT license.
