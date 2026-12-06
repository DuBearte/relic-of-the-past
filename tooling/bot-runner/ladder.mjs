/* @layer tooling-scripts @kind logic */
import { appendFileSync, mkdirSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { startBrain } from './brain.mjs';
import { boot } from './checkpoints.mjs';
import { LADDER } from './ladder.data.mjs';
import { parseArgs } from './ladder-args.mjs';
import { defaultVideoPath, startVideo } from './ladder-video.mjs';
import { MEMFS, loadCore, resolveInputs, setCheat, stageFiles } from './run-bot.mjs';

const here = dirname(fileURLToPath(import.meta.url));
const RECORD = join(here, 'ladder-record.txt');
const PATHING_RECORD = join(here, 'pathing-record.txt');
const DEVELOPER_TOOLS = 0x40000000;
const SRAM = 0xf000;
const MODULE = 0x10;
const GAME_OVER = 0x12;
const CHUNK = 600;
// The game-over screen can last less than CHUNK frames, so deaths are looked for every SLICE frames.
const SLICE = 60;
const BRAIN_FIRST_FRAMES = 2;
const STOP_STATE = 'ladder-stop';

const ramOf = (mod, call) => {
  const wram = call('WasmProbeWramPtr');
  return { get: (at) => mod.HEAPU8[wram + at], get16: (at) => mod.HEAPU8[wram + at] | (mod.HEAPU8[wram + at + 1] << 8) };
};

const holds = (ram, test) => {
  const v = ram.get(test.ram ?? SRAM + test.at);
  if (test.mask !== undefined) return (v & test.mask) !== 0;
  if (test.equals !== undefined) return v === test.equals;
  return v >= test.min;
};

const startGame = (mod, call, opts) => {
  call('WasmInitHeadless');
  call('WasmSetGateWord', 0, call('WasmGetGateWord', 0) | DEVELOPER_TOOLS);
  if (opts.state) {
    call('WasmLoadSram');
    if (call('WasmBotLoadState', MEMFS.start) !== 1) throw new Error(`the core could not load ${opts.state}`);
  } else {
    call('WasmDevRunFrame', 0);
    boot({ call, ram: ramOf(mod, call) });
  }
  if (call('WasmBotSetRomFile', MEMFS.rom) !== 1) throw new Error('the core could not read the ROM');
  call('WasmBotSeed', opts.seed);
  call('WasmBotSetPrebuild', 1);
  call('WasmBotSetCheat', 'all', 0);
  opts.cheats.forEach((spec) => setCheat(call, spec));
  if (call('WasmBotEnable', 1) !== 1) throw new Error('the bot would not start');
};

const startSphere = (ram) => {
  const first = LADDER.findIndex((rung) => !rung.any.some((t) => holds(ram, t)));
  const held = first < 0 ? LADDER.length : first;
  return held === 0 ? 0 : LADDER[held - 1].sphere;
};

const createClimb = (ram) => {
  const reached = new Array(LADDER.length).fill(false);
  const update = () => {
    let fresh = 0;
    LADDER.forEach((rung, i) => {
      if (!reached[i] && rung.any.some((t) => holds(ram, t))) { reached[i] = true; fresh++; }
    });
    return fresh;
  };
  const prefix = () => { const n = reached.indexOf(false); return n < 0 ? LADDER.length : n; };
  const extra = () => reached.slice(prefix()).filter(Boolean).length;
  return { update, prefix, extra, reached };
};

const whereNow = (mod) => mod.ccall('WasmBotStartLine', 'string', [], []).split(', hearts')[0];

const routeGap = (brain, state, rung) => {
  const check = brain.brain.data.get('check', rung.check);
  if (!check?.screenId) return undefined;
  try {
    const answer = brain.brain.route.findRoute({ from: state.from, to: check.screenId, items: state.items, keys: 'all' });
    if (answer.reachable) return undefined;
    return `no route to ${check.name}${answer.missing.length > 0 ? ` (missing ${answer.missing.join(', ')})` : ''}`;
  } catch (e) {
    return `no route to ${check.name} (${e.message})`;
  }
};

const mostFailed = (lines) => {
  const counts = new Map();
  for (const line of lines) {
    const m = line.match(/^\[brain\] giving up on (.+)$/);
    if (m) counts.set(m[1], (counts.get(m[1]) ?? 0) + 1);
  }
  return [...counts].sort((a, b) => b[1] - a[1])[0];
};

const brainReasons = (run, brain, next) => {
  const gap = next ? routeGap(brain, brain.readState(), next) : undefined;
  const failed = mostFailed(run.brainLines);
  const idle = run.brainLines.at(-1)?.startsWith('[brain] nothing to go for');
  return [
    gap,
    failed && failed[1] >= 2 ? `goal kept failing: ${failed[0]} (gave up ${failed[1]} times)` : undefined,
    idle ? 'the brain had nothing left to go for' : undefined,
  ].filter(Boolean);
};

const whyStopped = ({ run, brain, mod, opts, next }) => {
  if (run.end === 'deaths') return `died ${run.deathsSinceProgress} times without progress, last in ${run.lastDeath}`;
  if (run.end === 'done') return 'finished';
  const where = whereNow(mod);
  const reasons = brainReasons(run, brain, next);
  const stalled = run.end === 'stall' ? `no progress for ${opts.stall} frames` : `out of frames (${opts.frames}), last progress at frame ${run.lastProgress}`;
  return `${stalled} in ${where}${reasons.length > 0 ? `; ${reasons.join('; ')}` : ''}`;
};

// Runs up to n frames in SLICE steps, counting each game over once. Returns the frames run.
// With --video, the steps are --video-every frames long and each ends with a video frame.
const runChunk = ({ call, ram, run, trace }, n) => {
  let done = 0;
  const slice = run.video ? Math.min(SLICE, run.video.every) : SLICE;
  while (done < n) {
    const k = call('WasmBotRunFrames', Math.min(slice, n - done));
    if (k <= 0) break;
    done += k;
    const dead = ram.get(MODULE) === GAME_OVER;
    if (dead && !run.inGameOver) { run.deathsSinceProgress++; run.deaths++; run.lastDeath = run.where(); }
    run.inGameOver = dead;
    run.rooms.add(ram.get(0x1b) ? ram.get16(0xa0) : 0x8000 | ram.get(0x8a));
    trace?.(run.frame + done);
    run.video?.tick(run.frame + done, run.caption());
  }
  return done;
};

// LADDER_TRACE=1 prints each room change (with module, checks and health) to stderr.
const roomTracer = (ram, brain, shot) => {
  if (!process.env.LADDER_TRACE) return undefined;
  let last = -1;
  return (frame) => {
    shot?.(frame);
    const room = ram.get(0x1b) ? ram.get16(0xa0) : 0x8000 | ram.get(0x8a);
    const key = room | (ram.get(MODULE) << 16);
    if (key === last) return;
    last = key;
    console.error(`[trace] ${frame} room ${room.toString(16)} module ${ram.get(MODULE).toString(16)} checks ${brain.readState().done.size} hp ${ram.get(SRAM + 0x36d)}`);
  };
};

const climb = ({ call, ram, brain, opts, run }) => {
  const ladder = createClimb(ram);
  ladder.update();
  run.startRung = ladder.prefix();
  run.startExtra = ladder.extra();
  let checks = brain.readState().done.size;
  run.caption = () => {
    const n = ladder.prefix();
    return `${n} of ${LADDER.length} (${n > 0 ? LADDER[n - 1].name : 'none'}) · ${checks} checks · ${run.deaths} deaths`;
  };
  const step = { call, ram, run, trace: roomTracer(ram, brain, run.shot) };
  for (run.frame = 0; run.frame < opts.frames; run.frame += runChunk(step, Math.min(CHUNK, opts.frames - run.frame))) {
    brain.chooser.tick();
    const nowChecks = brain.readState().done.size;
    if (ladder.update() > 0 || nowChecks > checks) { run.lastProgress = run.frame; run.deathsSinceProgress = 0; }
    checks = nowChecks;
    if (ladder.prefix() === LADDER.length) { run.end = 'done'; break; }
    if (run.deathsSinceProgress >= opts.deaths) { run.end = 'deaths'; break; }
    if (run.frame - run.lastProgress >= opts.stall) { run.end = 'stall'; break; }
  }
  run.end ??= 'frames';
  return ladder;
};

const headline = (ladder, why) => {
  const n = ladder.prefix();
  const last = n > 0 ? LADDER[n - 1].name : 'nothing';
  const next = n < LADDER.length ? LADDER[n].name : 'the end';
  const extra = ladder.extra() > 0 ? ` [+${ladder.extra()} later rungs]` : '';
  return `reached ${n} of ${LADDER.length} (${last}), stopped at ${next}: ${why}${extra}`;
};

const saveStop = (mod, call, opts, log) => {
  call('WasmBotSaveState', STOP_STATE);
  call('WasmBotExportMemory');
  mkdirSync(opts.out, { recursive: true });
  for (const ext of ['', '.map', '.stuck']) {
    const from = `${MEMFS.states}/${STOP_STATE}.sav${ext}`;
    if (mod.FS.analyzePath(from).exists) writeFileSync(join(opts.out, `${STOP_STATE}.sav${ext}`), mod.FS.readFile(from));
  }
  if (mod.FS.analyzePath(MEMFS.map).exists) writeFileSync(join(opts.out, 'alttp-bot-map.txt'), mod.FS.readFile(MEMFS.map));
  writeFileSync(join(opts.out, 'run.log'), `${log.join('\n')}\n`);
  return join(resolve(opts.out), `${STOP_STATE}.sav`);
};

const record = (file, line) => {
  const date = new Date().toISOString().slice(0, 10);
  appendFileSync(file, `${date}  ${line}\n`);
};

const main = async () => {
  const opts = parseArgs(process.argv.slice(2));
  const inputs = { ...resolveInputs(opts), sram: undefined, map: undefined, stuck: undefined };
  const log = [];
  const { mod, call } = await loadCore({ ...opts, verbose: false, quiet: true, out: 'log' }, log);
  stageFiles(mod, inputs);
  startGame(mod, call, opts);
  const ram = ramOf(mod, call);
  const brainLines = [];
  // LADDER_BRAIN=1 prints the brain's lines to stderr as they come.
  const brain = await startBrain({ root: join(here, '..', '..'), mod, call, opts, log, framesFirst: BRAIN_FIRST_FRAMES, print: (line) => { brainLines.push(line); if (process.env.LADDER_BRAIN) console.error(line); } });
  if (opts.from) brain.setMinSphere(startSphere(ram));
  const shotRoom = process.env.LADDER_SHOT ? parseInt(process.env.LADDER_SHOT, 16) : -1;
  let shots = 0;
  const shot = shotRoom < 0 ? undefined : (frame) => {
    if (!ram.get(0x1b) || ram.get16(0xa0) !== shotRoom || shots >= 6 || frame % 600 !== 0) return;
    const p = call('WasmDevDumpFrame', 0);
    const w = call('WasmDevDumpFrameWidth'); const h = call('WasmDevDumpFrameHeight');
    const rgb = Buffer.alloc(w * h * 3);
    for (let i = 0; i < w * h; i++) { rgb[i * 3] = mod.HEAPU8[p + i * 4 + 2]; rgb[i * 3 + 1] = mod.HEAPU8[p + i * 4 + 1]; rgb[i * 3 + 2] = mod.HEAPU8[p + i * 4]; }
    mkdirSync(opts.out, { recursive: true });
    writeFileSync(join(opts.out, `shot-${shots++}-${frame}.ppm`), Buffer.concat([Buffer.from(`P6 ${w} ${h} 255\n`), rgb]));
  };
  const run = { shot, lastProgress: 0, deathsSinceProgress: 0, deaths: 0, inGameOver: false, rooms: new Set(), brainLines, where: () => whereNow(mod) };
  const videoFile = opts.video === undefined ? undefined : (opts.video === 'auto' ? defaultVideoPath(opts.data, opts.from) : resolve(opts.video));
  if (videoFile) run.video = startVideo({ mod, call, file: videoFile, every: opts.videoEvery });
  const start = whereNow(mod);
  const checksAtStart = brain.readState().done.size;
  console.log(`ladder: ${LADDER.length} rungs, ${opts.from ? `from checkpoint ${opts.from}` : 'fresh save'}, cheats ${opts.cheats.length > 0 ? opts.cheats.join(' ') : 'off'}, ${opts.frames} frames; start ${start}`);
  const began = Date.now();
  const ladder = climb({ call, ram, brain, opts, run });
  const n = ladder.prefix();
  const why = whyStopped({ run, brain, mod, opts, next: LADDER[n] });
  const reachedNames = LADDER.filter((_, i) => ladder.reached[i]).map((r) => r.name);
  console.log(`rungs held: ${reachedNames.join(', ') || 'none'}`);
  const state = saveStop(mod, call, opts, log);
  console.log(`played ${run.frame} frames (${run.deaths} deaths) in ${Math.round((Date.now() - began) / 1000)} s; stop state ${state} (replay: pnpm bot:run --state ${state} --brain)`);
  await brain.close();
  const line = headline(ladder, why);
  const cheatRun = opts.cheats.length > 0 && !opts.pathing ? ` (cheat run: ${opts.cheats.join(' ')})` : '';
  const fromRun = opts.from ? ` (from ${opts.from}, ${run.startRung} rungs held at the start)` : '';
  console.log(`${opts.pathing ? 'pathing' : 'ladder'}${cheatRun}${fromRun}: ${line}`);
  const file = opts.pathing ? PATHING_RECORD : RECORD;
  if (opts.record) { record(file, line); console.log(`recorded in ${file}`); }
  if (opts.summary) {
    const checks = brain.readState().done.size;
    writeFileSync(opts.summary, `${JSON.stringify({ from: opts.from ?? null, line, why, end: run.end, startRung: run.startRung, startExtra: run.startExtra, rungs: n, extra: ladder.extra(),
      checksAtStart, checks, newChecks: checks - checksAtStart, rooms: run.rooms.size, deaths: run.deaths, frames: run.frame, start, stop: whereNow(mod) })}\n`);
  }
  if (run.video) {
    const v = await run.video.finish(line);
    console.log(`video: ${v.file} (${v.seconds} s, ${v.speed}x, one frame in ${opts.videoEvery})`);
  }
};

main().then(() => process.exit(0), (e) => { console.error(`ladder: ${e.message}`); process.exit(1); });
