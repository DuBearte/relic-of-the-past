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
The run ends by printing one `[bot] cheat` line per cheat with how often it fired.
