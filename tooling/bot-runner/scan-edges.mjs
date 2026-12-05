/* @layer tooling-scripts @kind logic */
import { readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { homedir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { createServer } from 'vite';

const root = join(dirname(fileURLToPath(import.meta.url)), '..', '..');
const OUT = join(root, 'packages', 'navigation', 'src', 'route-query', 'edge-crossings.data.ts');
const NAV_QUERIES = 2048;
const DEVELOPER_TOOLS = 0x40000000;
const GRID = 64;
const CELLS = 128;
const WORLD_CELLS = 64;
const MIN_RUN = 2;
const DEPTH = 6;
const PASS_REQ = { free: null, obstacle: 'req', water: 'flippers' };

const loadAttrs = async () => {
  const server = await createServer({ root, configFile: false, logLevel: 'error', appType: 'custom', server: { middlewareMode: true, hmr: false, watch: null }, optimizeDeps: { noDiscovery: true, include: [] } });
  const data = await server.ssrLoadModule('/packages/game-data/src/index.ts');
  const attrs = data.OVERWORLD_TILE_ATTRS;
  await server.close();
  return attrs;
};

const loadCore = async (assets) => {
  const mod = await createRequire(import.meta.url)(join(root, 'apps', 'desktop', 'public', 'wasm', 'zelda3.js'))({ noInitialRun: true, print: () => {}, printErr: () => {} });
  mod.FS.writeFile('/zelda3_assets.dat', readFileSync(assets));
  mod.FS.mkdir('/saves');
  const call = (n, ...a) => mod.ccall(n, 'number', a.map(() => 'number'), a);
  call('WasmInitHeadless');
  call('WasmSetGateWord', 0, DEVELOPER_TOOLS);
  call('WasmSetGateWord', 3, call('WasmGetGateWord', 3) | NAV_QUERIES);
  call('WasmDevRunFrame', 0);
  call('WasmDevRunFrame', 0);
  return { mod, call };
};

const tileReq = (attrs, attr) => {
  const def = attrs[attr] ?? attrs[attr & ~1];
  if (!def || !(def.pass in PASS_REQ)) return undefined;
  return def.pass === 'obstacle' ? def.req ?? null : PASS_REQ[def.pass];
};

const runsOf = (open) => {
  const runs = [];
  let start = -1;
  for (let i = 0; i <= GRID; i++) {
    const ok = i < GRID && open[i] !== undefined;
    if (ok && start < 0) start = i;
    if (!ok && start >= 0) {
      if (i - start >= MIN_RUN) {
        const reqs = [...new Set(open.slice(start, i).filter(Boolean))];
        runs.push([start, i - 1, reqs.join('+')]);
      }
      start = -1;
    }
  }
  return runs;
};

const at = (grid, row, col) => grid[row * GRID + col];

const borderOpen = (attrs, a, b, side) => {
  const open = [];
  for (let i = 0; i < GRID; i++) {
    const tiles = [];
    for (let d = 0; d < DEPTH; d++) {
      tiles.push(side === 'east' ? at(a, i, GRID - 1 - d) : at(a, GRID - 1 - d, i));
      tiles.push(side === 'east' ? at(b, i, d) : at(b, d, i));
    }
    const reqs = tiles.map((t) => tileReq(attrs, t));
    open.push(reqs.includes(undefined) ? undefined : reqs.find(Boolean) ?? null);
  }
  return open;
};

const main = async () => {
  const data = join(homedir(), '.config', 'relic-of-the-past', 'Data', 'assets');
  const assets = process.argv[2] ?? join(data, readdirSync(data).find((n) => n.endsWith('.dat')));
  const attrs = await loadAttrs();
  const { mod, call } = await loadCore(assets);
  const grids = [];
  for (let cell = 0; cell < CELLS; cell++) {
    const ptr = call('WasmBuildOverworldAttrGrid', cell);
    grids.push(mod.HEAPU8.slice(ptr, ptr + GRID * GRID));
  }
  const rows = [];
  for (let cell = 0; cell < CELLS; cell++) {
    const east = cell % 8 !== 7 ? cell + 1 : null;
    const south = (cell % WORLD_CELLS) < WORLD_CELLS - 8 ? cell + 8 : null;
    for (const [side, next] of [['east', east], ['south', south]]) {
      if (next === null) continue;
      rows.push([cell, next, side, runsOf(borderOpen(attrs, grids[cell], grids[next], side))]);
    }
  }
  const body = rows.map(([a, b, side, runs]) => `  [${a}, ${b}, '${side}', ${JSON.stringify(runs).replace(/"/g, "'")}],`).join('\n');
  writeFileSync(OUT, `/* @layer shared-game @kind data */
import type { EdgeCrossingRow } from './route-query.type';

const EDGE_CROSSINGS: readonly EdgeCrossingRow[] = [
${body}
];

export { EDGE_CROSSINGS };
`);
  const none = rows.filter((r) => r[3].length === 0).length;
  console.log(`scanned ${rows.length} borders: ${rows.length - none} crossable, ${none} closed; wrote ${OUT}`);
};

main().then(() => process.exit(0), (e) => { console.error(`scan-edges: ${e.message}`); process.exit(1); });
