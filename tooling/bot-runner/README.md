# Headless bot runner

Plays the game with the ALttP bot in Node, with no window, no audio and no frame pacing (as fast
as the CPU allows, about 2,000 frames a second), then exits. It uses the WASM core the app runs
(`apps/desktop/public/wasm`, built by `node core/wasm-build/build.mjs`).

```bash
pnpm bot:run --frames 20000 --rom "path/to/Japan 1.0.sfc" --out /tmp/bot-run
```

The app's data folder is only read, never written, so a run can go alongside the app.
Same inputs and the same seed give the same run, frame for frame.

| Option | Meaning | Default |
| --- | --- | --- |
| `--frames N` | frames to play | 10000 |
| `--seed N` | the bot's own random seed | 1 |
| `--data DIR` | the app's data folder | `~/.config/relic-of-the-past/Data` |
| `--rom FILE` | ROM the bot reads its tables from | Japan 1.0 in `DATA/roms`, else the first `.sfc` |
| `--assets FILE` | zelda3 assets blob | first `.dat` in `DATA/assets` |
| `--profile NAME` | start from this profile's `saves/sram.dat`; `none` = fresh SRAM | `rando` |
| `--sram FILE` | start from this `sram.dat` instead | |
| `--map FILE` | the bot's map to start from; `none` = empty | `DATA/bot/alttp-bot-map.txt` |
| `--stuck FILE` | the stuck report to start from; `none` = empty | `DATA/bot/alttp-bot-stuck-report.txt` |
| `--out DIR` | write the run's map, stuck report and full log here | nothing written |
| `--cheat NAME=on\|off` | switch a bot cheat (repeatable; `all` for every one) | |
| `--verbose` | print every core and bot log line | summary only |

The bot's ROM tables are Japan 1.0 addresses; with another ROM it can stop on an assertion.
Randomizer chest overrides are not loaded, so the run plays vanilla item placements.
The run ends by printing one `[bot] cheat` line per cheat with how often it fired, the run report
(`[bot] run:` frames, checks collected, rooms and areas seen, damage, deaths, failed goals) and the
coverage report (`[bot] coverage:` overworld areas, underworld rooms and chests in the map, "x of y"
against the game's own tables).

## Regression check (`pnpm bot:check`)

Run before merging any bot PR, and paste its output in the PR. It plays the runs listed in
`check-baseline.txt` (about 35 s on 16 cores) and prints one line per run: `PASS`, `FAIL` (with what got
worse), `NEW` (no baseline for this machine yet), `SKIP` (start file missing) or `ERR`. It exits 1 when a
run is worse than its baseline and 2 when a run could not be played or the WASM core is older than
`core/alttp-bot`.

A check is counted each time the game hands Link an item (its item-receipt effect starts): a chest,
including the small rupee, bomb and arrow chests where Link does not hold the item up, an NPC's gift
or a heart piece. Three runs exist to collect checks, each with a 30,000-frame budget: `sanctuary-kak`
(from the Sanctuary towards Kakariko), `eastern-checks` (from the Eastern Palace entrance) and
`hyrule-castle` (from the castle checkpoint). Their check counts must stay above zero.

A run fails with fewer checks collected, rooms or overworld areas seen, or with more cheat writes,
deaths or distinct failed goals than its baseline line. Doing better passes and says so; `--update` then
raises the baseline (and records lines for runs marked `NEW`).

| Option | Meaning |
| --- | --- |
| `--make-starts` | build the saved-state starts first: 60,000 frames from the `rando` profile's save with an empty map, a state every 10,000 frames, into `DATA/bot/check/lw-10k.sav` ... `lw-60k.sav` |
| `--update` | write this machine's numbers into `check-baseline.txt` |
| `--only NAME[,NAME]` | play only these runs |
| `--keep DIR` | keep each run's map, goals and log in `DIR/<name>` |
| `--data DIR` | the app's data folder |

Each line of `check-baseline.txt` is: name, start, frames, start hash, then the numbers. A start is `save`
(the `rando` profile's save, empty bot map), `start:NAME` (`DATA/bot/check/NAME.sav`) or
`checkpoint:NAME` (`DATA/bot/checkpoints/NAME.sav`, roadmap item 5a). Starts are built locally from each
machine's own save, never committed, so the hash says which machine's start a line belongs to; a run can
have one line per machine. On a new machine: `pnpm bot:check --make-starts --update` once, then commit the
new lines. Checkpoint runs (`sanctuary`, `eastern`, `eastern-boss`, `sanctuary-kak`, `eastern-checks`, `hyrule-castle` so far) need `pnpm bot:checkpoints` first; checkpoints are
built the same on every machine, so their lines are shared. Add one run per dungeon (from its checkpoint)
as each dungeon item closes.

### Checkpoint ladders in the check (#134)

`bot:check` also plays `pnpm bot:ladder --from` each checkpoint listed in `check-ladders.txt` (brain on,
cheats off), next to the determinism runs. A line holds the rungs the ladder must reach and the checks
the run must collect; fewer of either fails (`ladder-<checkpoint>`). These are the only brain-on runs
in the check, so they catch a brain change the other runs can't see (PR 129 took eastern-palace from
5 rungs and 8 checks to 4 and 0 with every other run passing). They add about 2.5 minutes. `--update`
raises these lines too and never lowers them.

### Determinism and the baseline rule (#54)

`bot:check` also plays `opening` and `hyrule-castle` a second time on a core built with an unused
64 KiB global (`node core/wasm-build/build.mjs --layout-pad 65536`, into `apps/desktop/public/wasm-padded`;
bot:check builds it when it is missing or older than the normal core). Every address in that build
is different, and the two runs' logs must match line for line (`same-opening`, `same-hyrule-castle`), apart from the frame/file:line prefix and line numbers in
assert messages. A difference means some bot code depends on memory layout (a pointer value, an
uninitialised read, a print of the wrong width), so a change anywhere in the code could change the
bot's route. `pnpm bot:run` and `pnpm bot:ladder` take `--wasm FILE` to play on another core.

**Baseline rule.** Raising numbers in `check-baseline.txt` (`--update`) is always fine. Lowering any
number needs the owner's OK on the issue, with the before and after table. "The route shifted" is
not a reason on its own: since the determinism check, a run only changes when the bot's behaviour does.

## Progress ladder (`pnpm bot:ladder`)

The ladder asks one question: starting from a fresh save, with the brain on and every cheat off, how far
does the bot get through the game? It plays one long headless run and ends with one line:

    ladder: reached 3 of 40 (Zelda rescued), stopped at sanctuary reached: no progress for 36000 frames in room 12; goal kept failing: ...

- **N of M** counts rungs from the top of `ladder.data.mjs` until the first one that does not hold.
  Rungs reached out of order are shown as `[+K later rungs]` and do not raise N.
- **Stopped at** is the first rung that does not hold. **Why** is the best reason the run can give:
  `died N times without progress, last in <where>`; `no progress for <stall> frames in <where>` or
  `out of frames`, followed by what the brain knows: `no route to <check> (missing ...)` from the route
  query, `goal kept failing: <check> (gave up N times)`, or `the brain had nothing left to go for`.
- The stop is saved as `DATA/bot/ladder/ladder-stop.sav` (with the bot's map and run log next to it), so
  `pnpm bot:run --state <that file> --brain` replays it.

Options: `--frames N` (default 300000), `--from <checkpoint>` (start from `DATA/bot/checkpoints/<name>.sav`;
rungs the checkpoint's items already satisfy count as held), `--cheat NAME=on` (reported as a cheat run,
never the headline), `--stall N` (frames without a new rung or check before stopping, default 36000),
`--deaths N` (default 3), `--out DIR`, `--record`, `--video FILE|auto`, `--video-every N`.

### Watching a run (`--video`, #144)

`pnpm bot:ladder --video auto` (also with `--from`) saves the run as an mp4 that plays on a phone:
`auto` writes `DATA/bot/videos/ladder-<checkpoint or fresh>-<time>.mp4`
(`~/.config/relic-of-the-past/Data/bot/videos/`), or give a file. It keeps one frame in `--video-every`
(default 30) at 30 fps, so the video runs at 15x and a full 300,000-frame run is about 5.5 minutes.
The picture is the classic 256x224 screen, scaled 3x (768x672); a caption line shows the frame, the speed,
the rungs held, checks and deaths, and the last 6 s hold the stop line. Needs `ffmpeg` (with libass) on
the PATH. A video is made from the ROM: never commit one. Runs without `--video` are unchanged.

### Reference playthrough (`pnpm bot:ref-replay`, #146)

Upstream zelda3's `saves/ref` holds 13 chapter snapshots of a whole playthrough with its joypad log.
Put them in `DATA/bot/ref-playthrough/` (never commit them: they are save states). `pnpm bot:ref-replay`
replays chapters 1 to 13 headless, one after another (`--to N` stops early), and writes
`trace-NN.txt` per chapter next to them: every room / area change (from, to, where Link left and
entered, frames spent, and how the game moved him: door, stairs, hole, entrance, exit, edge, warp-tile,
mirror, flute, whirlpool, respawn or story-warp, read from the game's module and submodule), and every inventory, room-flag and overworld-flag change. Upstream's snapshot
layout does not load in this core (its PPU block differs), so chapter 1 starts from a reset and each
later one goes on from the previous replay's end, taking only WRAM and SRAM from its base snapshot;
the end of each chapter is compared with the file's own end state ("in sync" or "DESYNC").
For the glitch review, a `JUMP` line marks a one-frame position jump of more than 24 px while Link has
control (straight drops off overworld ledges are left out); the console shows the count per chapter.
It also rewrites `ref-playthrough-moves.txt` (committed, ids only): every distinct move of the game.
`bot:audit-routes` reads it: a room link the core does not show but the playthrough walked is
`proven-by-replay`, and a move with no exitable connection in the data is `replay-missing`
(`replay-world-warp` for mirror and portal moves between the worlds). A move the data has, but only
with a kind that does not fit how the game made it (say stairs where Link fell through a hole), is
`replay-wrong-kind`.
### Whole-game survey (`pnpm bot:survey`, #140)

Plays `bot:ladder --from` every checkpoint in `checkpoints.data.mjs` (brain on, cheats off, 120,000 frames
each by default, one after another) and writes `DATA/bot/survey/survey.md` (and `survey.json`): per
checkpoint the rungs held at the start and the end, whether the segment passed (more rungs than at the
start: a door checkpoint reaching its prize, a boss checkpoint winning it), new checks, rooms entered,
deaths, a first guess at the cause and the ladder's stop line; then one line per cause and
`segments passing: N of M`. Each run's log and stop state go to `DATA/bot/survey/<checkpoint>/`.
`--only a,b` runs some checkpoints, `--frames N` changes the budget, and `--record` appends the
segments line to `survey-record.txt`, which `bot:check` prints under the ladder headline.
`bot:ladder --summary FILE` writes one run's result as JSON; the survey uses it.

### The rungs

`ladder.data.mjs` is generated: `node tooling/bot-runner/ladder-gen.mjs` builds the vanilla placement
(`buildNormalPlacement()` in `packages/randomizer`), sweeps it sphere by sphere with the randomizer's own
rules (small keys assumed: the bot opens key doors itself), and keeps the progression items, pendants,
crystals and story events in that order. Each rung has a save test (an item byte, a pendant or crystal
bit, the progress byte); Ganon and the credits are appended by hand because the sweep stops short of Ganon.
Edit the tables in `ladder-gen.mjs`, not the data file. In a rung, `check` is the location or event that
gives it and `any` lists its tests, one of which must hold: `at` is a save byte (0x7EF000 + at), `ram` a
WRAM byte (0x7E0000 + ram), with `min`, `mask` or `equals`.

### The record

`ladder-record.txt` holds the headline (fresh save, cheats off) each time it goes up:
run `pnpm bot:ladder --record`, then add the PR that raised it at the end of the new line.
`pnpm bot:check` prints the latest line at the end.

### How it is used

- **The next task is whatever stopped the ladder.** Before claiming a roadmap item, run `pnpm bot:ladder`,
  read the stop line, and work on that. Open or reuse an issue named for the blocker and link the roadmap
  item it belongs to.
- **The second session works ahead** with `--from <checkpoint>` on the next rung that is not blocked by the
  same thing, so the two never fix the same stop.
- Work that is not on the path waits until it blocks a rung. The roadmap items stay the list of
  capabilities; the ladder decides their order.
- Every bot PR states the ladder headline before and after.

## Save states and replaying a stuck spot

| Option | Meaning | Default |
| --- | --- | --- |
| `--state FILE` | start from this game state; `FILE.map` and `FILE.stuck` are used when present | |
| `--save-every N` | save a state every N frames to `OUT/states/frame-<frame>.sav` (needs `--out`) | off |
| `--stuck-states N` | with `--out`, save a state at the first failure of each goal, at most N | 8 |

With `--out`, the first time a goal fails in a run the bot saves `OUT/states/stuck-<frame>.sav`, and
`--save-every` adds `frame-<frame>.sav` with the bot's map and stuck report beside it (`.map`, `.stuck`).
To replay a stuck spot, start a run from one of those files, as many times as needed:

```bash
pnpm bot:run --state /tmp/bot-run/states/frame-00020000.sav --frames 3000 --verbose
```

In the core, these are the bot's `save`/`load` hooks (`BotSave`/`BotLoad` in
`core/game-hooks/bot_bridge.c`, exported as `WasmBotSaveState`/`WasmBotLoadState`).

## Route questions

`pnpm bot:route` asks the dataset (`packages/navigation/src/route-query`, `findRoute`) whether one screen
can be reached from another with a given inventory, and if not, what is missing:

```bash
pnpm bot:route --from ow:0x2c --to room:0x90 --items "Power Glove,Lamp"
```

Screens are `screen-NNN`, `ow:<overworld area>`, `room:<underworld room>` or a screen name; items are
names or `item-NNN`. `--keys none` stops assuming every small and big key; `--events` and `--checks`
list story events and completed checks; `--indoors` keeps the route under a roof (a step onto an
overworld screen counts as blocked: Zelda leaves Link outdoors); `--json` prints the answer as JSON. The answer lists each
crossing on the route and what it still needs: requirement tokens (`moonpearl`, `lift.2`, ...) and
items from a connection's own `requirements`. The route needing the fewest blocked crossings wins.
Answers are only as good as the dataset; see the gaps filed from roadmap item 7.

`--save sram.dat [--slot N]` reads progress from a save (`packages/navigation/src/save-progress`,
`saveProgress`): small keys held per dungeon, the big keys, and the checks done. Alone it prints them;
with `--from`/`--to` the route uses them (the keys held instead of assuming every key, and the done
checks).

## Rooms mapped before entry (roadmap item 6, in progress)

When Link enters an underworld room, the bot maps the rooms its doors lead to before he walks in:
the core builds each one into game memory with the navigation loader, the bot maps it, and every byte
of game memory is put back (checked: game memory over 100,000 frames is identical with this on or as
a build-and-restore only). Doors facing each other across a room or cell border are linked, and nodes
carry game ids (room or overworld area, and slot or direction). `--no-prebuild` turns it off.
`--warp ROOM:COL:ROW[:PALACE]` puts Link in a room after loading (a test aid; the palace index sets the
current dungeon). `--goto ROOM:INDEX:TYPE` sends the bot to the map node with those game ids (an
underworld room or 0x8000 | overworld area; a chest slot or a direction 1-4 = U D L R; node type 2 =
chest, 3 = transition), as the app's planner will (roadmap item 9). `goals.txt` (the bot's goal list
with scores) is written to `--out` too.

Example (roadmap item 6's check): from a state outside the Eastern Palace whose map holds room 0xB9
only as prebuilt, `--goto 185:1:3` walks in through the entrance, through 0xB9 (never entered) to its
north door, and maps 0xA9 and its neighbours on the way.

## Route data audit (`pnpm bot:audit-routes`, #57)

Compares the route data (`packages/game-data` connections) with what the game core reports for every
underworld room, and prints what doesn't match, grouped by kind:

- `not-in-game`: an exitable connection between two rooms where the core has no door, staircase,
  pit or warp from one to the other. The header's pit slot counts only in rooms with pit tiles, and
  its warp slots only in rooms with warp-door tiles ((attr & 0xCF) == 0x89) on that border; a west or
  east door object in such a room is the warp itself, not a door to the room beside it.
- `edge-unconfirmed`: an `edge` or `door` to the room beside it with no door object behind it. Rooms
  can also join through open floor at their border, which the door list can't show, so these need
  the collision grids (or a walk) to settle.
- `missing`: the core has a door, staircase, pit or warp between two rooms the data knows, but the
  data has no exitable connection for it.
- `conditional-pit`: a `hole` to the room the header's pit slot names, in a room with no pit tile yet (a
  floor that opens when bombed or that falls away). Real, just not visible in the grid.
- `needs-walking-verifier`: a `stairs` or `teleport` link the core doesn't report. Some staircases
  between floors are missing from its stair scan, so these stay until a walk settles them.
- `split-room`: one room given several screens with no link between them (#84).
- `no-entrance-id`, `entrance-missing`: overworld entrances without an entrance id on the connection
  or its target screen, and entrances in the game's overworld table that no connection uses.
- `same-tiles`: two connections placed on the same tiles of a screen.
- `unplaced`: how many exitable connections have no tile placement (a count, not a finding).

Walking a finding: `pnpm bot:audit-verify [--rom JP] [--pair A:B,...] [--only connection-N,...] [--record]` warps the bot
into room A from the checkpoint of A's dungeon (setting the dungeon id, #125), lets it map around for
1,200 frames, then asks it for the way to room B (`WasmBotGoToward`) and records whether Link arrives.
Arriving proves the link (the finding is wrong); not arriving proves nothing, since the bot may lack
the way or the item. Each finding runs in its own process with a 120-second limit, because some
warps trip bot asserts. `--record` adds the links Link walked to `audit-proven.txt`, which
`bot:audit-routes` then lists as `proven-by-walk` instead of as findings.

Door placements: `node tooling/bot-runner/gen-placements.mjs` writes
`packages/game-data/src/data/connections/core-placements.data.ts`. A room-to-room `door` or `edge` with no
tile placement gets the core's edge door on that side when the room has exactly one there; the
records' own placements win. `--check` compares the core's doors with the placements the records
already have (94 agree, 1 differs: `connection-371`). Caves (rooms 0x100 and up) are skipped, since several places share a room index.
Read-only; it changes nothing. Not part of `bot:check` yet.

## Overworld edge crossings

`packages/navigation/src/route-query/edge-crossings.data.ts` is generated by
`node tooling/bot-runner/scan-edges.mjs` from the core's overworld collision grids
(`WasmBuildOverworldAttrGrid`). For each pair of neighbouring overworld cells (east or south) it lists
the runs of border tiles Link can cross, `[first, last, requirement]` along the border, where both
sides are passable six tiles deep (`lift.1` and the like for liftable tiles, `flippers` for water).
A pair with no run is closed: the route query treats a dataset edge between them as blocked
(`no-walkable-crossing`). Rerun the script after a change to the overworld data.

## Checkpoints

`pnpm bot:checkpoints` builds one save state per checkpoint into `Data/bot/checkpoints/<name>.sav`
(the app's data folder; the states are local and never committed). The table is
`tooling/bot-runner/checkpoints.data.mjs`: a name, a kind, a room, the inventory and the progress for
each. Building does not need the bot or a ROM, only the assets: it boots a new file (Start through the
title, one letter on name entry), and for each checkpoint sets the inventory and progress, then:

- `entrance`: loads the dungeon entrance the game's own entrance table leads to that room (the way the
  game enters a dungeon, sprites and all);
- `boss`: enters the dungeon, then puts Link inside the boss room's door (its first south door), with
  the dungeon's big key;
- `house`: puts Link above the room's south door and walks him out onto the overworld.

Start a run from one with `pnpm bot:run --state ~/.config/relic-of-the-past/Data/bot/checkpoints/<name>.sav`;
the run prints `[bot] start:` with where Link is and what he carries. Checkpoints are for testing: a
run that counts toward a dungeon item may start from one, the final vanilla runs may not.

| Checkpoint | Where |
| --- | --- |
| `sanctuary` | dungeon entrance, room 0x12 |
| `lost-woods-to-pedestal` | outside room 0xe1's door |
| `dark-world-village` | outside room 0xdb's door |
| `hyrule-castle` | dungeon entrance, room 0x61 |
| `eastern-palace` | dungeon entrance, room 0xc9 |
| `eastern-palace-boss` | boss room 0xc8 door (entered from 0xc9) |
| `desert-palace` | dungeon entrance, room 0x84 |
| `desert-palace-boss` | boss room 0x33 door (entered from 0x84) |
| `tower-of-hera` | dungeon entrance, room 0x77 |
| `tower-of-hera-boss` | boss room 0x07 door (entered from 0x77) |
| `castle-tower` | dungeon entrance, room 0xe0 |
| `castle-tower-boss` | boss room 0x20 door (entered from 0xe0) |
| `palace-of-darkness` | dungeon entrance, room 0x4a |
| `palace-of-darkness-boss` | boss room 0x5a door (entered from 0x4a) |
| `swamp-palace` | dungeon entrance, room 0x28 |
| `swamp-palace-boss` | boss room 0x06 door (entered from 0x28) |
| `skull-woods` | dungeon entrance, room 0x58 |
| `skull-woods-boss` | boss room 0x29 door (entered from 0x58) |
| `thieves-town` | dungeon entrance, room 0xdb |
| `thieves-town-boss` | boss room 0xac door (entered from 0xdb) |
| `ice-palace` | dungeon entrance, room 0x0e |
| `ice-palace-boss` | boss room 0xde door (entered from 0x0e) |
| `misery-mire` | dungeon entrance, room 0x98 |
| `misery-mire-boss` | boss room 0x90 door (entered from 0x98) |
| `turtle-rock` | dungeon entrance, room 0xd6 |
| `turtle-rock-boss` | boss room 0xa4 door (entered from 0xd6) |
| `ganons-tower` | dungeon entrance, room 0x0c |
| `ganons-tower-boss` | boss room 0x0d door (entered from 0x0c) |

## Brain and hands (roadmap item 9, in progress)

`--brain` lets a TypeScript planner pick the checks (`tooling/bot-runner/brain.mjs`). It reads the
inventory and done checks through the tracker. Which checks are in logic comes from `packages/randomizer`:
`computePlacementAvailability()` on the vanilla placement (`buildNormalPlacement()`), with small and big
keys counted as held because the bot opens key doors itself. Candidates are ranked by sphere (from the
same sweep as the ladder, `placement-spheres.mjs`), then by route length over the dataset (`findRoute`)
from Link's room or area, and the bot is sent to the first chest it has mapped (`WasmBotGoTo`). A chest it has
not mapped is steered toward one route step at a time: the room or area to leave, the way the next one
lies on the grid, and for underworld rooms the next room itself (`WasmBotGoToward`). The bot then takes
the door or staircase it knows leads there (a staircase's room comes from the room header), whatever way
it faces, and never one it knows leads somewhere else. The bot's own
chest, NPC and item goals wait (`WasmBotSetHostPicksChecks`); it only explores on its own when the
brain has nothing. The gifted hammer, gloves, lamp and hookshot and the seed read-ahead are off
(turn one back on with `--cheat NAME=on`). Lines starting `[brain]` show each choice.
