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

It runs the same C++ engine, compiled to JavaScript. After changing the engine,
the stats, the teams or `web/page.html`, rebuild it with `make web`, which needs
[Emscripten](https://emscripten.org).

## Adding stats from baseball-reference.com

The 1927, 1968, 2000 and 2024 seasons are included. To add another:

1. Open that season's **Standard Batting** or **Standard Pitching** page.
2. Above the player table choose *Share & Export > Get table as CSV*.
3. Save the text as `data/YEAR-batting.csv` or `data/YEAR-pitching.csv`.

The year comes from the start of the file name. PlateRunner does not download
pages itself.

## Building a team

Copy a file in `teams/`: nine `bat:` lines in batting order, then `pit:` lines
with the starter first. A real club such as `"NYY 1927"` also works; it uses the
nine hitters with the most plate appearances (positions are ignored), the
busiest starter and three relievers. Players traded mid-season are not on any
club, but can be named in a team file.

## How it works

- Each player's rates (strikeout, walk, single, homer...) are compared with
  their own league, with 50 average plate appearances mixed in to calm small
  samples, and adjusted for how common each event was in their era.
- Batter and pitcher are combined with the log5 method, on top of 2024 rates.
- Duels are scored by run value. Two batters each face average pitching; a
  batter facing a pitcher wins by beating what an average batter would do.
- Games track runners, steals, errors, double plays, wild pitches, pitching
  changes, extra innings and walk-offs. Two average teams score 4.24 runs
  each; real 2024 teams averaged 4.39.

Not modelled: individual fielding, ballparks, platoon splits, injuries.

## Data credit

The files in `data/` are derived from the Lahman Baseball Database, copyright
Sean Lahman (via the `Lahman` R package 14.0-0), rearranged into
baseball-reference's column layout. They remain under that database's terms,
not this repository's MIT license.
