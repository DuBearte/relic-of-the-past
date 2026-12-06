/* @layer tooling-scripts @kind logic */
// The checkpoint ladders in `pnpm bot:check` (#134): the brain-on runs the other check runs don't
// cover. Each line of check-ladders.txt is a checkpoint, the rungs it must reach and the checks it
// must collect; a run that reaches fewer of either fails.
import { spawn } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const LADDER = join(here, 'ladder.mjs');
const BASELINE = join(here, 'check-ladders.txt');

const readLines = () => readFileSync(BASELINE, 'utf8').split('\n')
  .filter((l) => l.trim() && !l.startsWith('#'))
  .map((l) => { const [from, rungs, checks] = l.trim().split(/\s+/); return { from, rungs: Number(rungs), checks: Number(checks) }; });

const play = (from, out) => new Promise((done) => {
  const child = spawn(process.execPath, [LADDER, '--from', from, '--out', out], { stdio: ['ignore', 'pipe', 'pipe'], windowsHide: true });
  let text = '';
  child.stdout.on('data', (d) => { text += d; });
  child.stderr.on('data', (d) => { text += d; });
  child.on('close', (code) => done({ code, text }));
});

const playLine = async (line, dir) => {
  const out = join(dir, line.from);
  const { code, text } = await play(line.from, out);
  const headline = text.match(/^ladder.*: reached (\d+) of \d+.*$/m);
  let log = '';
  try { log = readFileSync(join(out, 'run.log'), 'utf8'); } catch { /* no log */ }
  const checks = log.match(/^\[bot\] run: checks collected \(items received\) (\d+)/m);
  const name = `ladder-${line.from}`;
  if (code !== 0 || !headline || !checks) return { status: 'error', name, note: text.trim().split('\n').slice(-2).join(' | ') };
  const got = { rungs: Number(headline[1]), checks: Number(checks[1]) };
  const worse = [['rungs', got.rungs, line.rungs], ['checks', got.checks, line.checks]].filter(([, g, b]) => g < b);
  const better = [['rungs', got.rungs, line.rungs], ['checks', got.checks, line.checks]].filter(([, g, b]) => g > b);
  const summary = `rungs ${got.rungs}, checks ${got.checks}`;
  if (worse.length > 0) return { status: 'fail', name, got, note: `${summary}  ${worse.map(([m, g, b]) => `${m} ${g} (baseline ${b})`).join(', ')}` };
  return { status: 'pass', name, got, note: `${summary}${better.length > 0 ? `  better: ${better.map(([m, g, b]) => `${m} ${g} (baseline ${b})`).join(', ')} (raise the baseline with --update)` : ''}` };
};

const checkLadders = async () => {
  const dir = mkdtempSync(join(tmpdir(), 'bot-check-ladders-'));
  const lines = readLines();
  const results = await Promise.all(lines.map((l) => playLine(l, dir)));
  rmSync(dir, { recursive: true, force: true });
  return results.map((r, i) => ({ ...r, line: lines[i] }));
};

// --update raises lines that did better; it never lowers one (README, the baseline rule).
const raiseLadders = (results) => {
  const text = readFileSync(BASELINE, 'utf8').split('\n').map((l) => {
    const r = results.find((x) => x.got && l.trim().split(/\s+/)[0] === x.line.from && !l.startsWith('#'));
    if (!r) return l;
    const rungs = Math.max(r.line.rungs, r.got.rungs);
    const checks = Math.max(r.line.checks, r.got.checks);
    return `${r.line.from.padEnd(16)}${String(rungs).padEnd(7)}${checks}`;
  });
  writeFileSync(BASELINE, text.join('\n'));
};

export { checkLadders, raiseLadders };
