/* @layer tooling-scripts @kind logic */
import { existsSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { defaults } from './run-bot.mjs';

const usage = `pnpm bot:ladder [--frames N] [--from CHECKPOINT] [--cheat NAME=on] [--stall N] [--deaths N] [--out DIR] [--video FILE|auto] [--pathing] [--record]

Plays one headless run with the brain on and every cheat off, from a fresh save (or a checkpoint),
and climbs the ladder in tooling/bot-runner/ladder.data.mjs. Ends with one line:
  ladder: reached N of M (<last rung>), stopped at <next rung>: <why>
  --frames N     frame budget (default 300000)
  --from NAME    start from DATA/bot/checkpoints/NAME.sav (pnpm bot:checkpoints builds them)
  --cheat X=on   turn a cheat on; the result is reported as a cheat run, never as the headline
  --stall N      stop after N frames with no new rung and no new check (default 36000)
  --deaths N     stop after N deaths with no progress in between (default 3)
  --out DIR      where the stop state, map and log go (default DATA/bot/ladder)
  --video FILE   save the run as an mp4 (FILE, or auto: DATA/bot/videos/ladder-<from>-<time>.mp4); needs ffmpeg
  --video-every N  keep one frame in N (1 to 60, default 30: 15x speed at 30 fps)
  --summary FILE write the result as one JSON line (used by pnpm bot:survey)
  --pathing      pathing run (#175): only the health cheat on, so what stops it is the way, not a death;
                 prints its own line, pathing: reached N of M ..., never the headline
  --record       append the headline to tooling/bot-runner/ladder-record.txt (fresh save, no cheats only),
                 or with --pathing the pathing line to pathing-record.txt (fresh save only)`;

const VALUE_OPTIONS = {
  '--frames': (o, v) => { o.frames = Number(v); },
  '--from': (o, v) => { o.from = v; },
  '--cheat': (o, v) => { o.cheats.push(v); },
  '--stall': (o, v) => { o.stall = Number(v); },
  '--deaths': (o, v) => { o.deaths = Number(v); },
  '--out': (o, v) => { o.out = v; },
  '--data': (o, v) => { o.data = v; },
  '--rom': (o, v) => { o.rom = v; },
  '--seed': (o, v) => { o.seed = Number(v); },
  '--wasm': (o, v) => { o.wasm = resolve(v); },
  '--video': (o, v) => { o.video = v; },
  '--summary': (o, v) => { o.summary = resolve(v); },
  '--video-every': (o, v) => { o.videoEvery = Number(v); },
};

const readFlags = (argv, opts) => {
  for (let i = 0; i < argv.length; i++) {
    const flag = argv[i];
    if (flag === '--help' || flag === '-h') { console.log(usage); process.exit(0); }
    if (flag === '--record') { opts.record = true; continue; }
    if (flag === '--pathing') { opts.pathing = true; continue; }
    const set = VALUE_OPTIONS[flag];
    if (set === undefined) throw new Error(`unknown option ${flag} (see --help)`);
    if (i + 1 >= argv.length) throw new Error(`${flag} needs a value`);
    set(opts, argv[++i]);
  }
};

const validate = (opts) => {
  if (![opts.frames, opts.stall, opts.deaths, opts.seed].every((n) => Number.isInteger(n) && n >= 0)) throw new Error('--frames, --stall, --deaths and --seed take whole numbers');
  if (!Number.isInteger(opts.videoEvery) || opts.videoEvery < 1 || opts.videoEvery > 60) throw new Error('--video-every takes a whole number from 1 to 60');
  if (opts.cheats.some((c) => !/^\w+=on$/.test(c))) throw new Error('--cheat takes NAME=on');
  if (opts.pathing && opts.cheats.length > 0) throw new Error('--pathing sets its own cheat (health); no other --cheat with it');
  if (opts.record && (opts.from || opts.cheats.length > 0)) throw new Error('--record is only for a fresh save, with no --cheat');
};

const parseArgs = (argv) => {
  const opts = { ...defaults(), frames: 300000, stall: 36000, deaths: 3, profile: 'none', map: 'none', stuck: 'none', record: false, videoEvery: 30 };
  readFlags(argv, opts);
  validate(opts);
  if (opts.pathing) opts.cheats.push('health=on');
  opts.out ??= join(opts.data, 'bot', 'ladder');
  if (opts.from) opts.state = join(opts.data, 'bot', 'checkpoints', `${opts.from}.sav`);
  if (opts.state && !existsSync(opts.state)) throw new Error(`no checkpoint ${opts.state} (build them with pnpm bot:checkpoints)`);
  return opts;
};

export { parseArgs };
