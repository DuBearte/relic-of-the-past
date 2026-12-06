/* @layer tooling-scripts @kind logic */
import { spawn, spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { copyFileSync, existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, statSync } from 'node:fs';
import { cpus, homedir, tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { BASELINE, METRICS, judge, readBaseline, updateBaseline } from './check-baseline.mjs';
import { checkLadders, raiseLadders } from './check-ladders.mjs';

const here = dirname(fileURLToPath(import.meta.url));
const RUNNER = join(here, 'run-bot.mjs');
const WASM = join(here, '..', '..', 'apps', 'desktop', 'public', 'wasm', 'zelda3.wasm');
const BOT_SRC = join(here, '..', '..', 'core', 'alttp-bot');
const LADDER_RECORD = join(here, 'ladder-record.txt');
const SURVEY_RECORD = join(here, 'survey-record.txt');
const PADDED_JS = join(here, '..', '..', 'apps', 'desktop', 'public', 'wasm-padded', 'zelda3.js');
const PADDED_WASM = join(dirname(PADDED_JS), 'zelda3.wasm');
const BUILD = join(here, '..', '..', 'core', 'wasm-build', 'build.mjs');
const LAYOUT_PAD = 65536;
// Runs played twice for the determinism check (#54): on the normal core and on one built with an
// unused 64 KiB global (every address moved). The two logs must match line for line.
const DETERMINISM_RUNS = ['opening', 'hyrule-castle'];
const START_FRAMES = 60000;
const START_EVERY = 10000;

const usage = `pnpm bot:check [--update] [--make-starts] [--only NAME[,NAME]] [--data DIR] [--keep DIR]

Plays every run in tooling/bot-runner/check-baseline.txt and compares it with its baseline.
  --make-starts  build the saved-state starts (DATA/bot/check/) from the "rando" profile's save first
  --update       write this machine's numbers into the baseline (new runs, and runs that did better)
  --only         play only these runs
  --keep DIR     keep each run's output (map, log) in DIR/<name>
Exit code 0 = every run passed, 1 = a run did worse than its baseline, 2 = a run could not be played.`;

const parseArgs = (argv) => {
  const opts = { update: false, makeStarts: false, only: undefined, data: join(homedir(), '.config', 'relic-of-the-past', 'Data'), keep: undefined };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === '--update') opts.update = true;
    else if (a === '--make-starts') opts.makeStarts = true;
    else if (a === '--only') opts.only = argv[++i].split(',');
    else if (a === '--data') opts.data = argv[++i];
    else if (a === '--keep') opts.keep = argv[++i];
    else if (a === '--help' || a === '-h') { console.log(usage); process.exit(0); }
    else throw new Error(`unknown option ${a} (see --help)`);
  }
  return opts;
};

const startsDir = (opts) => join(opts.data, 'bot', 'check');
const startArgs = (opts, start) => {
  if (start === 'save') return { args: ['--map', 'none', '--stuck', 'none'], files: [] };
  const [kind, name] = start.split(':');
  const dir = { start: startsDir(opts), checkpoint: join(opts.data, 'bot', 'checkpoints') }[kind];
  if (dir === undefined) throw new Error(`unknown start ${start}`);
  const file = join(dir, `${name}.sav`);
  const sidecars = ['map', 'stuck'].map((e) => `${file}.${e}`).filter(existsSync);
  return { args: ['--state', file, ...(sidecars.some((s) => s.endsWith('.map')) ? [] : ['--map', 'none']), ...(sidecars.some((s) => s.endsWith('.stuck')) ? [] : ['--stuck', 'none'])], files: [file, ...sidecars], missing: !existsSync(file) };
};

const profileSave = (opts) => {
  const dir = join(opts.data, 'profiles');
  for (const id of existsSync(dir) ? readdirSync(dir) : []) {
    const p = join(dir, id, 'profile.json');
    const s = join(dir, id, 'saves', 'sram.dat');
    if (existsSync(p) && existsSync(s) && JSON.parse(readFileSync(p, 'utf8')).name === 'rando') return s;
  }
  return undefined;
};

const hashOf = (files) => {
  const h = createHash('sha1');
  for (const f of files) h.update(readFileSync(f));
  return h.digest('hex').slice(0, 10);
};

const runNode = (args) => new Promise((done) => {
  const child = spawn(process.execPath, [RUNNER, ...args], { stdio: ['ignore', 'pipe', 'pipe'], windowsHide: true });
  let out = '';
  child.stdout.on('data', (d) => { out += d; });
  child.stderr.on('data', (d) => { out += d; });
  child.on('close', (code) => done({ code, out }));
});

const parseReport = (out) => {
  const num = (re) => { const m = out.match(re); return m ? Number(m[1]) : undefined; };
  const cheats = [...out.matchAll(/^\[bot\] cheat \S+\s+on\s+(\d+)/gm)].reduce((s, m) => s + Number(m[1]), 0);
  const r = {
    checks: num(/^\[bot\] run: checks collected \(items received\) (\d+)/m),
    rooms: num(/^\[bot\] run: rooms seen (\d+)/m),
    areas: num(/overworld areas seen (\d+)/m),
    cheats,
    deaths: num(/deaths (\d+)/m),
    stuck: num(/^\[bot\] run: goals failed \d+ \((\d+) distinct\)/m),
  };
  return Object.values(r).some((v) => v === undefined) ? undefined : r;
};

const pool = async (items, size, fn) => {
  const results = new Array(items.length);
  let next = 0;
  const worker = async () => { while (next < items.length) { const i = next++; results[i] = await fn(items[i], i); } };
  await Promise.all(Array.from({ length: Math.min(size, items.length) }, worker));
  return results;
};

const makeStarts = async (opts) => {
  const save = profileSave(opts);
  if (save === undefined) throw new Error(`--make-starts needs a profile named "rando" with a save in ${opts.data}/profiles`);
  const buildDir = mkdtempSync(join(tmpdir(), 'bot-check-starts-'));
  console.log(`building starts: ${START_FRAMES} frames from ${save}, a state every ${START_EVERY}`);
  const { code, out } = await runNode(['--frames', String(START_FRAMES), '--save-every', String(START_EVERY), '--stuck-states', '0', '--map', 'none', '--stuck', 'none', '--out', buildDir, '--data', opts.data]);
  if (code !== 0) throw new Error(`building the starts failed:\n${out}`);
  mkdirSync(startsDir(opts), { recursive: true });
  for (let f = START_EVERY; f <= START_FRAMES; f += START_EVERY) {
    const from = join(buildDir, 'states', `frame-${String(f).padStart(8, '0')}.sav`);
    const to = join(startsDir(opts), `lw-${f / 1000}k.sav`);
    for (const ext of ['', '.map', '.stuck']) if (existsSync(from + ext)) copyFileSync(from + ext, to + ext);
  }
  rmSync(buildDir, { recursive: true, force: true });
  console.log(`wrote ${START_FRAMES / START_EVERY} starts to ${startsDir(opts)}`);
};

const staleWasm = () => {
  if (!existsSync(WASM)) return 'no WASM core; build it with node core/wasm-build/build.mjs';
  const built = statSync(WASM).mtimeMs;
  const newer = readdirSync(BOT_SRC).filter((n) => statSync(join(BOT_SRC, n)).mtimeMs > built);
  return newer.length > 0 ? `the WASM core is older than core/alttp-bot (${newer.slice(0, 3).join(', ')}); rebuild it first` : undefined;
};

const playRun = async (opts, run) => {
  const start = startArgs(opts, run.start);
  if (start.missing) return { status: 'skip', note: `no start file (${run.start}${run.start.startsWith('start:') ? '; build with --make-starts' : ''})` };
  const files = run.start === 'save' ? [profileSave(opts)].filter(Boolean) : start.files;
  const hash = hashOf(files);
  const out = opts.keep ? join(opts.keep, run.name) : undefined;
  const { code, out: text } = await runNode(['--frames', String(run.frames), '--data', opts.data, ...start.args, ...(out ? ['--out', out] : [])]);
  const got = code === 0 ? parseReport(text) : undefined;
  if (got === undefined) return { status: 'error', hash, note: text.trim().split('\n').slice(-3).join(' | ') };
  return { status: 'played', hash, got };
};

// Build the padded core when it is missing or older than the normal one.
const paddedCore = () => {
  if (existsSync(PADDED_WASM) && statSync(PADDED_WASM).mtimeMs >= statSync(WASM).mtimeMs) return undefined;
  console.log('building the padded core for the determinism check (node core/wasm-build/build.mjs --layout-pad 65536)');
  // The build prints a lot (compiler warnings); past spawnSync's 1 MiB default it reports a failure.
  const r = spawnSync(process.execPath, [BUILD, '--layout-pad', String(LAYOUT_PAD)], { encoding: 'utf8', windowsHide: true, maxBuffer: 64 * 1024 * 1024 });
  return r.status === 0 ? undefined : `building the padded core failed: ${(r.stdout + r.stderr).trim().split('\n').slice(-2).join(' | ')}`;
};

// A log line without what is allowed to differ between builds: the frame/file:line prefix and the
// line numbers in assert messages.
const logLines = (file) => readFileSync(file, 'utf8').split('\n').map((l) => l.replace(/^\[\d+ +[^\]]*\]/, '').replace(/(\.c):\d+/g, '$1'));

const determinism = async (opts, rows) => {
  const failed = paddedCore();
  if (failed) return [{ status: 'error', name: 'determinism', note: failed }];
  const dir = mkdtempSync(join(tmpdir(), 'bot-check-determinism-'));
  const runs = DETERMINISM_RUNS.map((n) => rows.find((r) => r.name === n)).filter(Boolean);
  const results = await pool(runs, 2, async (run) => {
    const start = startArgs(opts, run.start);
    if (start.missing) return { status: 'skip', name: `same-${run.name}`, note: `no start file (${run.start})` };
    const play = (tag, extra) => runNode(['--frames', String(run.frames), '--data', opts.data, ...start.args, '--out', join(dir, `${run.name}-${tag}`), ...extra]);
    const [a, b] = await Promise.all([play('normal', []), play('padded', ['--wasm', PADDED_JS])]);
    if (a.code !== 0 || b.code !== 0) return { status: 'error', name: `same-${run.name}`, note: 'a run failed' };
    const la = logLines(join(dir, `${run.name}-normal`, 'run.log'));
    const lb = logLines(join(dir, `${run.name}-padded`, 'run.log'));
    const at = la.findIndex((l, i) => l !== lb[i]);
    if (at < 0 && la.length === lb.length) return { status: 'pass', name: `same-${run.name}`, note: `normal and padded builds match, ${la.length} log lines` };
    const line = at < 0 ? Math.min(la.length, lb.length) : at;
    return { status: 'fail', name: `same-${run.name}`, note: `normal and padded builds differ at log line ${line + 1}: "${(la[line] ?? '').trim().slice(0, 80)}" vs "${(lb[line] ?? '').trim().slice(0, 80)}"` };
  });
  rmSync(dir, { recursive: true, force: true });
  return results;
};

const summary = (r) => (r.got ? METRICS.map(([m]) => `${m} ${r.got[m]}`).join(', ') : '');

const ladderHeadline = () => {
  const lines = existsSync(LADDER_RECORD) ? readFileSync(LADDER_RECORD, 'utf8').split('\n').filter((l) => l.trim() && !l.startsWith('#')) : [];
  const head = lines.length > 0 ? `ladder headline (recorded ${lines.at(-1)})` : 'ladder headline: none recorded yet (pnpm bot:ladder --record)';
  const seg = existsSync(SURVEY_RECORD) ? readFileSync(SURVEY_RECORD, 'utf8').split('\n').filter((l) => l.trim() && !l.startsWith('#')).at(-1) : undefined;
  return seg ? `${head}\nsurvey (recorded ${seg})` : head;
};

const main = async () => {
  const opts = parseArgs(process.argv.slice(2));
  const stale = staleWasm();
  if (stale) { console.error(`bot:check: ${stale}`); process.exit(2); }
  if (opts.makeStarts) await makeStarts(opts);
  const rows = readBaseline();
  const seen = new Set();
  const runs = rows.filter((r) => !seen.has(r.name) && seen.add(r.name)).filter((r) => !opts.only || opts.only.includes(r.name));
  const began = Date.now();
  const results = await pool(runs, Math.max(1, cpus().length - 1), async (run) => {
    const res = await playRun(opts, run);
    return res.status === 'played' ? judge(run, res, rows) : res;
  });
  results.forEach((res, i) => {
    const tag = { pass: 'PASS', fail: 'FAIL', new: 'NEW ', skip: 'SKIP', error: 'ERR ' }[res.status];
    console.log(`${tag} ${runs[i].name.padEnd(12)} ${summary(res)}${res.note ? `  ${res.note}` : ''}`);
  });
  const [same, ladders] = opts.only ? [[], []] : await Promise.all([determinism(opts, rows), checkLadders()]);
  same.push(...ladders);
  for (const res of same) console.log(`${{ pass: 'PASS', fail: 'FAIL', skip: 'SKIP', error: 'ERR ' }[res.status]} ${res.name.padEnd(12)} ${res.note}`);
  const count = (s) => [...results, ...same].filter((r) => r.status === s).length;
  console.log(`bot:check: ${count('pass')} passed, ${count('fail')} failed, ${count('new')} without a baseline, ${count('skip')} skipped, ${count('error')} errors, in ${Math.round((Date.now() - began) / 1000)} s`);
  if (opts.update) { updateBaseline(rows, results, runs); raiseLadders(ladders); console.log(`updated ${BASELINE} and check-ladders.txt`); }
  console.log(ladderHeadline());
  if (count('error') > 0) process.exit(2);
  process.exit(count('fail') > 0 ? 1 : 0);
};

main().catch((e) => { console.error(`bot:check: ${e.message}`); process.exit(2); });
