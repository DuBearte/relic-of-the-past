/* @layer tooling-scripts @kind logic */
import { readFileSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const BASELINE = join(dirname(fileURLToPath(import.meta.url)), 'check-baseline.txt');
const METRICS = [['checks', 'up'], ['rooms', 'up'], ['areas', 'up'], ['cheats', 'down'], ['deaths', 'down'], ['stuck', 'down']];
const COLUMNS = ['name', 'start', 'frames', 'hash', ...METRICS.map(([m]) => m)];

const readBaseline = () => {
  const runs = [];
  for (const raw of readFileSync(BASELINE, 'utf8').split('\n')) {
    const line = raw.replace(/#.*/, '').trim();
    if (line === '') continue;
    const f = line.split(/\s+/);
    const row = Object.fromEntries(COLUMNS.map((c, i) => [c, f[i] ?? '-']));
    row.frames = Number(row.frames);
    runs.push(row);
  }
  return runs;
};

const writeBaseline = (rows) => {
  const head = readFileSync(BASELINE, 'utf8').split('\n').filter((l) => l.startsWith('#'));
  const width = COLUMNS.map((c) => Math.max(c.length, ...rows.map((r) => String(r[c]).length)));
  const fmt = (r) => COLUMNS.map((c, i) => String(r[c]).padEnd(width[i])).join('  ').trimEnd();
  writeFileSync(BASELINE, `${[...head, ...rows.map(fmt)].join('\n')}\n`);
};

const compare = (got, base) => {
  const worse = [];
  const better = [];
  for (const [m, dir] of METRICS) {
    const want = Number(base[m]);
    if (Number.isNaN(want)) continue;
    const diff = got[m] - want;
    if (diff === 0) continue;
    ((dir === 'up') === (diff > 0) ? better : worse).push(`${m} ${got[m]} (baseline ${want})`);
  }
  return { worse, better };
};

const judge = (run, result, baseRows) => {
  const base = baseRows.find((b) => b.name === run.name && b.hash === result.hash);
  if (base === undefined || base.checks === '-') return { ...result, status: 'new', note: `no baseline for start ${result.hash} on this machine; record it with --update` };
  const { worse, better } = compare(result.got, base);
  if (worse.length > 0) return { ...result, status: 'fail', note: worse.join(', ') };
  return { ...result, status: 'pass', note: better.length > 0 ? `better: ${better.join(', ')} (raise the baseline with --update)` : '' };
};

const updateBaseline = (rows, results, runs) => {
  const next = rows.map((r) => ({ ...r }));
  results.forEach((res, i) => {
    if (!['new', 'pass'].includes(res.status)) return;
    const run = runs[i];
    let row = next.find((r) => r.name === run.name && r.hash === res.hash);
    if (row === undefined) {
      row = next.find((r) => r.name === run.name && r.hash === '-');
      if (row === undefined) {
        row = { ...run };
        next.splice(next.findLastIndex((r) => r.name === run.name) + 1, 0, row);
      }
    }
    Object.assign(row, { hash: res.hash }, res.got);
  });
  writeBaseline(next);
};

export { BASELINE, METRICS, judge, readBaseline, updateBaseline };
