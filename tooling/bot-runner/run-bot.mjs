/* @layer tooling-scripts @kind logic */
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { homedir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { performance } from 'node:perf_hooks';
import { fileURLToPath } from 'node:url';
import { startBrain } from './brain.mjs';

const here = dirname(fileURLToPath(import.meta.url));
const WASM_JS = join(here, '..', '..', 'apps', 'desktop', 'public', 'wasm', 'zelda3.js');
const JP10_SHA1 = 'E7E852F0159CE612E3911164878A9B08B3CB9060';
const COPIER_HEADER = 512;
const ROM_BANK = 0x8000;
const MEMFS = { assets: '/zelda3_assets.dat', rom: '/alttp_bot_rom.sfc', map: '/alttp_bot_map.txt', stuck: '/alttp_bot_stuck.txt', goals: '/goals.txt', states: '/bot_states', start: '/bot_start.sav' };
const OUT_FILES = { map: 'alttp-bot-map.txt', stuck: 'alttp-bot-stuck-report.txt', goals: 'goals.txt' };
const CHUNK = 600;
const DEVELOPER_TOOLS = 0x40000000;
const DUNGEON_ID = 0x040c;
const SUMMARY_LINE = /^\[bot\] (cheat|run:|coverage:|skipped|saved state|loaded state)|Going to|Reached the requested|No node with game id|Prebuilt room/;

const VALUE_OPTIONS = {
  '--frames': (o, v) => { o.frames = Number(v); },
  '--seed': (o, v) => { o.seed = Number(v); },
  '--data': (o, v) => { o.data = v; },
  '--rom': (o, v) => { o.rom = v; },
  '--assets': (o, v) => { o.assets = v; },
  '--profile': (o, v) => { o.profile = v; },
  '--sram': (o, v) => { o.sram = v; },
  '--map': (o, v) => { o.map = v; },
  '--stuck': (o, v) => { o.stuck = v; },
  '--out': (o, v) => { o.out = v; },
  '--cheat': (o, v) => { o.cheats.push(v); },
  '--state': (o, v) => { o.state = v; },
  '--wasm': (o, v) => { o.wasm = resolve(v); },
  '--save-every': (o, v) => { o.saveEvery = Number(v); },
  '--stuck-states': (o, v) => { o.stuckStates = Number(v); },
  '--warp': (o, v) => { o.warp = v.split(':').map(Number); },
  '--goto': (o, v) => { o.goto = v.split(':').map(Number); },
};

const FLAG_OPTIONS = {
  '--verbose': (o) => { o.verbose = true; },
  '--no-prebuild': (o) => { o.prebuild = false; },
  '--brain': (o) => { o.brain = true; },
};

const defaults = () => ({ prebuild: true, frames: 10000, seed: 1, saveEvery: 0, stuckStates: 8, data: join(homedir(), '.config', 'relic-of-the-past', 'Data'), profile: 'rando', cheats: [], verbose: false });

const isCount = (n) => Number.isInteger(n) && n >= 0;

const parseArgs = (argv) => {
  const opts = defaults();
  for (let i = 0; i < argv.length; i++) {
    const flag = argv[i];
    if (FLAG_OPTIONS[flag]) { FLAG_OPTIONS[flag](opts); continue; }
    if (flag === '--help' || flag === '-h') { console.log(readFileSync(join(here, 'README.md'), 'utf8')); process.exit(0); }
    const set = VALUE_OPTIONS[flag];
    if (set === undefined) throw new Error(`unknown option ${flag} (see --help)`);
    if (i + 1 >= argv.length) throw new Error(`${flag} needs a value`);
    set(opts, argv[++i]);
  }
  if (![opts.frames, opts.seed, opts.saveEvery, opts.stuckStates].every(isCount)) throw new Error('--frames, --seed, --save-every and --stuck-states take whole numbers');
  if (opts.saveEvery > 0 && !opts.out) throw new Error('--save-every needs --out');
  return opts;
};

const filesIn = (dir, ...exts) => (existsSync(dir) ? readdirSync(dir).filter((n) => exts.some((e) => n.toLowerCase().endsWith(e))).sort().map((n) => join(dir, n)) : []);

const romSha1 = (bytes) => createHash('sha1').update(bytes.length % ROM_BANK === COPIER_HEADER ? bytes.subarray(COPIER_HEADER) : bytes).digest('hex').toUpperCase();

const pickRom = (opts) => {
  if (opts.rom) return opts.rom;
  const roms = filesIn(join(opts.data, 'roms'), '.sfc', '.smc');
  const jp = roms.find((f) => romSha1(readFileSync(f)) === JP10_SHA1);
  if (jp === undefined && roms.length > 0) console.error('warning: no Japan 1.0 ROM in the library; the bot may stop on its ROM tables (use --rom FILE)');
  return jp ?? roms[0];
};

const profileSram = (dir, id, name) => {
  const file = join(dir, id, 'profile.json');
  const sram = join(dir, id, 'saves', 'sram.dat');
  if (!existsSync(file) || !existsSync(sram)) return undefined;
  return JSON.parse(readFileSync(file, 'utf8')).name === name ? sram : undefined;
};

const pickSram = (opts) => {
  if (opts.sram) return opts.sram;
  if (opts.profile === 'none') return undefined;
  const dir = join(opts.data, 'profiles');
  const found = (existsSync(dir) ? readdirSync(dir) : []).map((id) => profileSram(dir, id, opts.profile)).find(Boolean);
  if (found === undefined) throw new Error(`no profile named "${opts.profile}" with a save in ${dir} (use --profile none or --sram FILE)`);
  return found;
};

const orDefault = (value, fallback) => {
  if (value === 'none') return undefined;
  return value ?? (existsSync(fallback) ? fallback : undefined);
};

const required = (value, message) => {
  if (value === undefined) throw new Error(message);
  return value;
};

const sidecar = (state, ext) => (state !== undefined && existsSync(`${state}.${ext}`) ? `${state}.${ext}` : undefined);

const resolveInputs = (opts) => {
  required(existsSync(opts.wasm ?? WASM_JS) || undefined, `no WASM core at ${opts.wasm ?? WASM_JS}; build it with node core/wasm-build/build.mjs`);
  return {
    assets: required(opts.assets ?? filesIn(join(opts.data, 'assets'), '.dat')[0], `no assets blob in ${opts.data}/assets (use --assets FILE)`),
    rom: required(pickRom(opts), `no ROM in ${opts.data}/roms (use --rom FILE)`),
    sram: pickSram(opts),
    state: opts.state,
    map: orDefault(opts.map, sidecar(opts.state, 'map') ?? join(opts.data, 'bot', 'alttp-bot-map.txt')),
    stuck: orDefault(opts.stuck, sidecar(opts.state, 'stuck') ?? join(opts.data, 'bot', 'alttp-bot-stuck-report.txt')),
  };
};

const loadCore = async (opts, log) => {
  const print = (line) => {
    if (opts.out) log.push(line);
    if (opts.verbose || (!opts.quiet && SUMMARY_LINE.test(line))) console.log(line);
  };
  const factory = createRequire(import.meta.url)(opts.wasm ?? WASM_JS);
  const mod = await factory({ noInitialRun: true, print, printErr: print });
  const call = (name, ...args) => mod.ccall(name, 'number', args.map((a) => (typeof a === 'string' ? 'string' : 'number')), args);
  return { mod, call };
};

const stageFiles = (mod, inputs) => {
  mod.FS.writeFile(MEMFS.assets, readFileSync(inputs.assets));
  mod.FS.mkdir('/saves');
  if (inputs.sram) mod.FS.writeFile('/saves/sram.dat', readFileSync(inputs.sram));
  mod.FS.writeFile(MEMFS.rom, readFileSync(inputs.rom));
  if (inputs.map) mod.FS.writeFile(MEMFS.map, readFileSync(inputs.map));
  if (inputs.stuck) mod.FS.writeFile(MEMFS.stuck, readFileSync(inputs.stuck));
  if (inputs.state) mod.FS.writeFile(MEMFS.start, readFileSync(inputs.state));
};

const setCheat = (call, spec) => {
  const [name, state] = spec.split('=');
  const known = ['on', 'off'].includes(state) && call('WasmBotSetCheat', name, state === 'on' ? 1 : 0) === 1;
  if (!known) throw new Error(`bad --cheat ${spec} (NAME=on|off)`);
};

const warpTo = (mod, call, [room, col, row, palace]) => {
  call('WasmProbeWarpToRoom', room, col, row);
  if (palace === undefined) return;
  call('WasmSetGateWord', 0, call('WasmGetGateWord', 0) | DEVELOPER_TOOLS);
  const wram = call('WasmProbeWramPtr');
  if (wram === 0) throw new Error('--warp could not reach game memory to set the dungeon');
  mod.HEAPU8[wram + DUNGEON_ID] = palace;
};

const startBot = (mod, call, opts, inputs) => {
  call('WasmInitHeadless');
  call('WasmLoadSram');
  if (call('WasmBotSetRomFile', MEMFS.rom) !== 1) throw new Error(`the core could not read ${inputs.rom}`);
  if (inputs.state && call('WasmBotLoadState', MEMFS.start) !== 1) throw new Error(`the core could not load ${inputs.state}`);
  if (opts.warp) warpTo(mod, call, opts.warp);
  call('WasmBotSeed', opts.seed);
  call('WasmBotSetPrebuild', opts.prebuild ? 1 : 0);
  if (opts.out) call('WasmBotSaveStuckStates', opts.stuckStates);
  opts.cheats.forEach((spec) => setCheat(call, spec));
  if (call('WasmBotEnable', 1) !== 1) throw new Error('the bot would not start');
};

const nextStop = (done, frames, saveEvery) => {
  const toSave = saveEvery > 0 ? saveEvery - (done % saveEvery) : Infinity;
  return Math.min(CHUNK, frames - done, toSave);
};

const playFrames = (call, opts, chooser) => {
  const start = performance.now();
  for (let done = 0; done < opts.frames;) {
    chooser?.tick();
    done += call('WasmBotRunFrames', nextStop(done, opts.frames, opts.saveEvery));
    if (opts.saveEvery > 0 && done % opts.saveEvery === 0) call('WasmBotSaveState', `frame-${String(done).padStart(8, '0')}`);
  }
  return (performance.now() - start) / 1000;
};

const GOTO_AFTER_FRAMES = 2;


const goThenPlay = (call, opts) => {
  const first = Math.min(GOTO_AFTER_FRAMES, opts.frames);
  call('WasmBotRunFrames', first);
  if (call('WasmBotGoTo', ...opts.goto) !== 1) console.error(`warning: no map node matches --goto ${opts.goto.join(':')}`);
  return playFrames(call, { ...opts, frames: opts.frames - first });
};

const writeOutputs = (mod, out, log) => {
  mkdirSync(out, { recursive: true });
  for (const [key, name] of Object.entries(OUT_FILES)) {
    if (mod.FS.analyzePath(MEMFS[key]).exists) writeFileSync(join(out, name), mod.FS.readFile(MEMFS[key]));
  }
  writeFileSync(join(out, 'run.log'), `${log.join('\n')}\n`);
  const states = mod.FS.analyzePath(MEMFS.states).exists ? mod.FS.readdir(MEMFS.states).filter((n) => !n.startsWith('.')) : [];
  if (states.length > 0) mkdirSync(join(out, 'states'), { recursive: true });
  for (const name of states) writeFileSync(join(out, 'states', name), mod.FS.readFile(`${MEMFS.states}/${name}`));
  console.log(`wrote the map, stuck report, log and ${states.length} state files to ${resolve(out)}`);
};

const main = async () => {
  const opts = parseArgs(process.argv.slice(2));
  const inputs = resolveInputs(opts);
  const log = [];
  const { mod, call } = await loadCore(opts, log);
  stageFiles(mod, inputs);
  console.log(`rom ${inputs.rom}\nsave ${inputs.sram ?? '(fresh)'}\nmap ${inputs.map ?? '(empty)'}\nseed ${opts.seed}, ${opts.frames} frames`);
  startBot(mod, call, opts, inputs);
  console.log(`[bot] start: ${mod.ccall('WasmBotStartLine', 'string', [], [])}`);
  const brain = opts.brain ? await startBrain({ root: join(here, '..', '..'), mod, call, opts, log, framesFirst: GOTO_AFTER_FRAMES }) : undefined;
  const secs = opts.goto ? goThenPlay(call, opts) : playFrames(call, opts, brain?.chooser);
  await brain?.close();
  call('WasmBotExportMemory');
  console.log(`played ${opts.frames} frames (bot ticked ${call('WasmBotFrame')}) in ${secs.toFixed(1)} s, ${Math.round(opts.frames / Math.max(secs, 1e-3))} frames/s`);
  if (opts.out) writeOutputs(mod, opts.out, log);
};

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  main().then(() => process.exit(0), (e) => {
    console.error(`run-bot: ${e.message}`);
    process.exit(1);
  });
}

export { MEMFS, WASM_JS, defaults, loadCore, resolveInputs, setCheat, stageFiles };
