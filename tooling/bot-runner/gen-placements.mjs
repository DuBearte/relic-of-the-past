/* @layer tooling-scripts @kind logic */
// node tooling/bot-runner/gen-placements.mjs [--check]: tile placements for room-to-room doors,
// generated from the game core's door table (#57 step 2). A connection gets one only when the core
// leaves no doubt: an edge door facing the connection's room, and only one such door in the room.
// Writes packages/game-data/src/data/connections/core-placements.data.ts; --check compares the
// generated placements with the ones the records already have and writes nothing.
import { readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { homedir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { createServer } from 'vite';

const root = join(dirname(fileURLToPath(import.meta.url)), '..', '..');
const OUT = join(root, 'packages', 'game-data', 'src', 'data', 'connections', 'core-placements.data.ts');
const DOOR_RECORD = 7;
const EDGE = 12;
const FAR_EDGE = 52;
const LAST = 63;
const SIDES = ['north', 'south', 'west', 'east'];

const loadCore = async () => {
  const dir = join(homedir(), '.config', 'relic-of-the-past', 'Data', 'assets');
  const mod = await createRequire(import.meta.url)(join(root, 'apps', 'desktop', 'public', 'wasm', 'zelda3.js'))({ noInitialRun: true, print: () => {}, printErr: () => {} });
  mod.FS.writeFile('/zelda3_assets.dat', readFileSync(join(dir, readdirSync(dir).find((n) => n.endsWith('.dat')))));
  mod.FS.mkdir('/saves');
  const call = (n, ...a) => mod.ccall(n, 'number', a.map(() => 'number'), a);
  call('WasmInitHeadless');
  call('WasmSetGateWord', 0, 0x40000000);
  call('WasmSetGateWord', 3, call('WasmGetGateWord', 3) | 2048);
  call('WasmDevRunFrame', 0);
  call('WasmDevRunFrame', 0);
  return { mod, call };
};

// The room's doors on its outer edge, one per position (the table lists a door's frame and its
// shutter or lock as two entries at the same place): side, col, row, layer.
const edgeDoors = (mod, call, room) => {
  const H = mod.HEAPU8;
  const p = call('WasmGetRoomDoorInfo', room);
  if (H[p] !== 1) return [];
  const doors = new Map();
  for (let i = 0; i < H[p + 1]; i++) {
    const o = p + 3 + i * DOOR_RECORD;
    const [dir, col, row, layer] = [H[o], H[o + 1], H[o + 2], H[o + 6]];
    const onEdge = dir === 0 ? row < EDGE : dir === 1 ? row >= FAR_EDGE : dir === 2 ? col < EDGE : col >= FAR_EDGE;
    if (onEdge) doors.set(`${dir}:${col}:${row}`, { side: SIDES[dir], col, row, layer });
  }
  return [...doors.values()];
};

// A door's two tiles on the room's border, the way the records place doors (e.g. room 0x61's
// south door: core col 30, tiles x 31-32 at y 63).
const placementOf = ({ side, col, row, layer }) => {
  const vertical = side === 'north' || side === 'south';
  const fixed = side === 'north' || side === 'west' ? 0 : LAST;
  const tiles = vertical ? [{ x: col + 1, y: fixed }, { x: col + 2, y: fixed }] : [{ x: fixed, y: row + 1 }, { x: fixed, y: row + 2 }];
  const rect = vertical ? { x: col + 1, y: fixed, w: 2, h: 1 } : { x: fixed, y: row + 1, w: 1, h: 2 };
  return { form: 'border', side, rect, tiles, layer };
};

const sideToward = (from, to) => ({ [from - 16]: 'north', [from + 16]: 'south', [from - 1]: 'west', [from + 1]: 'east' })[to];

const main = async () => {
  const check = process.argv.includes('--check');
  const server = await createServer({ root, configFile: false, logLevel: 'error', appType: 'custom', server: { middlewareMode: true, hmr: false, watch: null }, optimizeDeps: { noDiscovery: true, include: [] } });
  const data = await server.ssrLoadModule('/packages/game-data/src/index.ts');
  // Connections placed by the previous run of this generator count as unplaced in the records.
  const { CORE_PLACEMENTS: generated } = await server.ssrLoadModule('/packages/game-data/src/data/connections/core-placements.data.ts');
  const { mod, call } = await loadCore();
  const room = (screenId) => data.get('screen', screenId)?.gameId?.roomIndex;
  const out = [];
  let agree = 0;
  let disagree = 0;
  for (const c of data.find('connection', (x) => x.kind === 'door' || x.kind === 'edge')) {
    const from = room(c.screenId);
    const to = room(data.get('connection', c.toConnectionId)?.screenId);
    if (from === undefined || to === undefined || from >= 0x100 || to >= 0x100) continue;
    const side = sideToward(from, to);
    if (!side) continue;
    const doors = edgeDoors(mod, call, from).filter((d) => d.side === side);
    if (doors.length !== 1) continue;
    const placement = placementOf(doors[0]);
    if (!generated.has(c.id) && (c.placement?.tiles?.length ?? 0) > 0) {
      const same = c.placement.tiles.every((t) => placement.tiles.some((u) => u.x === t.x && u.y === t.y));
      if (same) agree++; else { disagree++; if (check) console.log(`differs: ${c.id} records ${JSON.stringify(c.placement.tiles)} core ${JSON.stringify(placement.tiles)}`); }
      continue;
    }
    out.push([c.id, placement]);
  }
  await server.close();
  console.log(`placed connections: ${agree} agree with the core, ${disagree} differ; ${out.length} unplaced ones get a placement`);
  if (check) return;
  const lit = (v) => (Array.isArray(v) ? `[${v.map(lit).join(', ')}]` : typeof v === 'object' ? `{ ${Object.entries(v).map(([k, x]) => `${k}: ${lit(x)}`).join(', ')} }` : typeof v === 'string' ? `'${v}'` : String(v));
  const body = out.map(([id, p]) => `  ['${id}', ${lit(p)}],`).join('\n');
  writeFileSync(OUT, `/* @layer shared-game @kind data */
// Generated by tooling/bot-runner/gen-placements.mjs from the game core's door table (#57); do not
// edit by hand. Room-to-room doors whose records have no tile placement, placed on the one edge door
// the core reports on that side of the room.
import type { ConnectionPlacement } from '../types';

const CORE_PLACEMENTS: ReadonlyMap<string, ConnectionPlacement> = new Map([
${body}
]);

export { CORE_PLACEMENTS };
`);
  console.log(`wrote ${OUT}`);
};

main().then(() => process.exit(0), (e) => { console.error(`gen-placements: ${e.stack}`); process.exit(1); });
