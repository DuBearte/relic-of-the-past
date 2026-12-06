/* @layer tooling-scripts @kind logic */
// pnpm bot:survey (#140): plays `bot:ladder --from` every checkpoint (brain on, cheats off), one
// after another, and writes one table: how far each run got, deaths, the stop line and a first
// guess at its cause. Re-run it after a merge to see what moved.
import { spawnSync } from 'node:child_process';
import { appendFileSync, existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { CHECKPOINTS } from './checkpoints.data.mjs';
import { defaults } from './run-bot.mjs';

const here = dirname(fileURLToPath(import.meta.url));

const usage = `pnpm bot:survey [--frames N] [--only a,b,...] [--out DIR] [--seed N] [--pathing] [--record]

Plays pnpm bot:ladder --from every checkpoint in checkpoints.data.mjs (brain on, cheats off) and writes
DIR/survey.md (default DATA/bot/survey) with one row per checkpoint and a count per cause.
  --frames N   frame budget per run (default 120000)
  --only LIST  only these checkpoints (comma separated)
  --seed N     bot seed (default 1)
  --timeout S  wall-clock limit per run in seconds (default 600); a run past it is recorded as timed out
  --pathing    pathing runs (bot:ladder --pathing, health cheat on), written to DIR/survey.md, default DATA/bot/survey-pathing
  --record     append "segments passing: N of M" to tooling/bot-runner/survey-record.txt (full survey only)`;

const parse = (argv) => {
  const opts = { frames: 120000, timeout: 600, seed: 1, only: undefined, out: undefined, data: defaults().data };
  for (let i = 0; i < argv.length; i++) {
    const flag = argv[i];
    if (flag === '--help' || flag === '-h') { console.log(usage); process.exit(0); }
    if (flag === '--record') { opts.record = true; continue; }
    if (flag === '--pathing') { opts.pathing = true; continue; }
    const v = argv[++i];
    if (v === undefined) throw new Error(`${flag} needs a value`);
    if (flag === '--frames') opts.frames = Number(v);
    else if (flag === '--seed') opts.seed = Number(v);
    else if (flag === '--timeout') opts.timeout = Number(v);
    else if (flag === '--only') opts.only = v.split(',');
    else if (flag === '--out') opts.out = v;
    else if (flag === '--data') opts.data = v;
    else throw new Error(`unknown option ${flag} (see --help)`);
  }
  if (opts.record && opts.pathing) throw new Error('--record is for the cheats-off survey only');
  opts.out ??= join(opts.data, 'bot', opts.pathing ? 'survey-pathing' : 'survey');
  return opts;
};

// First guess at the cause from the stop line; the issue's summary refines it by hand.
const causeOf = (r) => {
  if (r.timedOut) return 'survey: run timed out';
  if (r.error) return 'survey: run did not start';
  if (r.end === 'done') return 'finished';
  if (r.end === 'deaths') return 'death';
  if (/no route to/.test(r.why)) return 'no route (route data or requirements)';
  if (/goal kept failing/.test(r.why)) return 'goal keeps failing';
  if (/nothing left to go for/.test(r.why)) return 'brain has no goal';
  if (r.end === 'frames') return 'out of frames';
  return 'stalled, no reason given';
};

const runOne = (cp, opts) => {
  const out = join(opts.out, cp.name);
  const summary = join(out, 'summary.json');
  mkdirSync(out, { recursive: true });
  rmSync(summary, { force: true });
  const args = [join(here, 'ladder.mjs'), '--from', cp.name, '--frames', String(opts.frames), '--seed', String(opts.seed),
    '--data', opts.data, '--out', out, '--summary', summary, ...(opts.pathing ? ['--pathing'] : [])];
  const began = Date.now();
  const r = spawnSync(process.execPath, args, { encoding: 'utf8', maxBuffer: 64 << 20, timeout: opts.timeout * 1000 });
  writeFileSync(join(out, 'ladder.log'), `${r.stdout ?? ''}${r.stderr ?? ''}`);
  const seconds = Math.round((Date.now() - began) / 1000);
  if (r.error?.code === 'ETIMEDOUT') return { name: cp.name, kind: cp.kind, timedOut: true, error: `timed out after ${opts.timeout} s (the planner was slow or stuck; see ${join(out, 'ladder.log')})`, seconds };
  if (r.status !== 0 || !existsSync(summary)) {
    const last = `${r.stderr ?? ''}${r.stdout ?? ''}`.trim().split('\n').at(-1) ?? '';
    return { name: cp.name, kind: cp.kind, error: last || `exit ${r.status}`, seconds };
  }
  return { name: cp.name, kind: cp.kind, seconds, ...JSON.parse(readFileSync(summary, 'utf8')) };
};

// A run passes its segment when it holds more rungs than at the start (in order or not): a door
// checkpoint reaching its boss's prize, a boss checkpoint winning it.
const gained = (r) => !r.error && r.rungs + r.extra > r.startRung + (r.startExtra ?? 0);

const cell = (s) => String(s).replace(/\|/g, '\\|');

const table = (rows, opts) => {
  const head = [
    `# Bot survey (${new Date().toISOString().slice(0, 16).replace('T', ' ')} UTC, ${opts.frames} frames per run, seed ${opts.seed})`,
    '',
    '| checkpoint | kind | rungs (start → end) | segment | new checks | rooms | deaths | frames | cause | stop |',
    '|---|---|---|---|---|---|---|---|---|---|',
  ];
  const lines = rows.map((r) => (r.error
    ? `| ${r.name} | ${r.kind} | – | – | – | – | – | – | ${causeOf(r)} | ${cell(r.error)} |`
    : `| ${r.name} | ${r.kind} | ${r.startRung} → ${r.rungs}${r.extra ? ` (+${r.extra})` : ''} | ${gained(r) ? 'pass' : 'no'} | ${r.newChecks} | ${r.rooms} | ${r.deaths} | ${r.frames} | ${causeOf(r)} | ${cell(r.why)} |`));
  const byCause = new Map();
  for (const r of rows) byCause.set(causeOf(r), [...(byCause.get(causeOf(r)) ?? []), r.name]);
  const summary = ['', '## By cause', '', ...[...byCause].sort((a, b) => b[1].length - a[1].length).map(([c, names]) => `- **${c}** (${names.length}): ${names.join(', ')}`)];
  return [...head, ...lines, ...summary, '', `Segments passing: ${rows.filter(gained).length} of ${rows.length}`, ''].join('\n');
};

const main = () => {
  const opts = parse(process.argv.slice(2));
  const list = CHECKPOINTS.filter((cp) => !opts.only || opts.only.includes(cp.name));
  if (list.length === 0) throw new Error('no checkpoint matches --only');
  mkdirSync(opts.out, { recursive: true });
  const rows = [];
  for (const cp of list) {
    const r = runOne(cp, opts);
    rows.push(r);
    console.log(`survey: ${r.name}: ${r.error ? `error: ${r.error}` : `${r.startRung} → ${r.rungs} rungs, ${r.newChecks} checks, ${r.deaths} deaths; ${causeOf(r)}`} (${r.seconds} s)`);
    writeFileSync(join(opts.out, 'survey.md'), table(rows, opts));
    writeFileSync(join(opts.out, 'survey.json'), `${JSON.stringify(rows, null, 1)}\n`);
  }
  console.log(`survey: wrote ${join(opts.out, 'survey.md')}`);
  const line = `segments passing: ${rows.filter(gained).length} of ${rows.length} (${opts.frames} frames per checkpoint, seed ${opts.seed})`;
  console.log(`survey: ${line}`);
  if (opts.record) {
    if (opts.only) throw new Error('--record is only for the full survey');
    appendFileSync(join(here, 'survey-record.txt'), `${new Date().toISOString().slice(0, 10)}  ${line}\n`);
  }
};

try { main(); } catch (e) { console.error(`survey: ${e.message}`); process.exit(1); }
