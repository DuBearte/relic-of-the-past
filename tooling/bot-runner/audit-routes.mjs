/* @layer tooling-scripts @kind logic */
// pnpm bot:audit-routes: compare the route data (packages/game-data connections) with what the game
// core reports for each room, and list what doesn't match (#57). Read-only: prints findings.
import { readdirSync, readFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { homedir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { createServer } from 'vite';

const root = join(dirname(fileURLToPath(import.meta.url)), '..', '..');
const NAV_QUERIES = 2048;
const DEVELOPER_TOOLS = 0x40000000;
const ROOMS = 0x128;
const EDGE = 8;
const FAR_EDGE = 56;
const STAIR_RECORD = 4;
const DOOR_RECORD = 7;

const loadData = async () => {
  const server = await createServer({ root, configFile: false, logLevel: 'error', appType: 'custom', server: { middlewareMode: true, hmr: false, watch: null }, optimizeDeps: { noDiscovery: true, include: [] } });
  const data = await server.ssrLoadModule('/packages/game-data/src/index.ts');
  return { data, close: () => server.close() };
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

// Rooms a door leads to: a door on the room's outer edge goes to the room beside it; one inside
// the room (between its quarters) stays in the room.
const doorTarget = (room, dir, col, row) => {
  if (dir === 0) return row < EDGE ? room - 16 : room;
  if (dir === 1) return row >= FAR_EDGE ? room + 16 : room;
  if (dir === 2) return col < EDGE ? room - 1 : room;
  return col >= FAR_EDGE ? room + 1 : room;
};

// Every room the core says room |room| leads to, with how: door, stairs, warp, pit, open edge.
const coreLinks = (mod, call, room) => {
  const links = new Map();
  const add = (to, how) => { if (to !== room && to >= 0 && to < ROOMS) links.set(to, [...(links.get(to) ?? []), how]); };
  const H = mod.HEAPU8;
  let p = call('WasmGetRoomDoorInfo', room);
  if (H[p] === 1) {
    for (let i = 0; i < H[p + 1]; i++) {
      const o = p + 3 + i * DOOR_RECORD;
      add(doorTarget(room, H[o], H[o + 1], H[o + 2]), `door ${['N', 'S', 'W', 'E'][H[o]]}`);
    }
  }
  p = call('WasmGetRoomStairInfoFor', room);
  for (let i = 0; i < H[p]; i++) add(H[p + 2 + i * STAIR_RECORD], 'stairs');
  p = call('WasmGetRoomTravelDestinationsFor', room);
  const travel = [...H.slice(p, p + 5)];
  return { links, travel };
};

const hex = (n) => `0x${n.toString(16)}`;

const GRID = 64;
const LOWER = 0x1000;
const DOORWAY_DEPTH = 6;
// Tiles Link can stand on at a room's edge: floor, water, and doorway tiles (0x80-0x9F walkways
// between rooms, 0xF0-0xFF locked or shutter doors).
const passable = (a) => a === 0x00 || a === 0x08 || a === 0x09 || (a >= 0x80 && a <= 0x9f) || a >= 0xf0;

const roomGrid = (mod, call, room, cache) => {
  if (!cache.has(room)) {
    const p = call('WasmBuildRoomAttrGrid', room);
    cache.set(room, mod.HEAPU8.slice(p, p + 2 * LOWER));
  }
  return cache.get(room);
};

// Whether the shared border of two side-by-side rooms has a tile Link can cross: on either layer,
// a row (or column) whose last tiles in |a| and first tiles in |b| are passable.
const borderOpen = (mod, call, a, b, cache) => {
  const ga = roomGrid(mod, call, a, cache);
  const gb = roomGrid(mod, call, b, cache);
  const east = b === a + 1;
  for (const layer of [0, LOWER]) {
    for (let i = 0; i < GRID; i++) {
      let ok = true;
      for (let d = 0; d < DOORWAY_DEPTH && ok; d++) {
        const ta = east ? ga[layer + i * GRID + (GRID - 1 - d)] : ga[layer + (GRID - 1 - d) * GRID + i];
        const tb = east ? gb[layer + i * GRID + d] : gb[layer + d * GRID + i];
        ok = passable(ta) && passable(tb);
      }
      if (ok) return true;
    }
  }
  return false;
};

const indoorRoom = (screen) => screen?.gameId?.roomIndex;

const auditRooms = (data, mod, call, findings) => {
  const conns = data.find('connection', () => true);
  const byRoom = new Map();
  for (const c of conns) {
    const from = indoorRoom(data.get('screen', c.screenId));
    const to = indoorRoom(data.get('screen', data.get('connection', c.toConnectionId)?.screenId));
    if (from === undefined || to === undefined || from === to || !c.canExit) continue;
    if (from >= 0x100 || to >= 0x100) continue; // caves share room indexes between places
    byRoom.set(from, [...(byRoom.get(from) ?? []), { c, to }]);
  }
  const rooms = new Set([...byRoom.keys(), ...[...byRoom.values()].flat().map((l) => l.to)]);
  const cache = new Map();
  for (const room of [...rooms].sort((a, b) => a - b)) {
    const { links, travel } = coreLinks(mod, call, room);
    for (const next of [room + 1, room + 16]) {
      if (next < 0x100 && (next !== room + 1 || room % 16 !== 15) && borderOpen(mod, call, room, next, cache)) {
        links.set(next, [...(links.get(next) ?? []), 'open edge']);
      }
    }
    for (const prev of [room - 1, room - 16]) {
      if (prev >= 0 && (prev !== room - 1 || room % 16 !== 0) && borderOpen(mod, call, prev, room, cache)) {
        links.set(prev, [...(links.get(prev) ?? []), 'open edge']);
      }
    }
    // The header's pit and warp-door slots are filled even in rooms without pits or warp doors, so
    // they only vouch for a hole or teleport the data already has; they never count as missing.
    const travelTo = new Set([travel[0], travel[3], travel[4]].filter(Boolean));
    const dataTo = new Set((byRoom.get(room) ?? []).map((l) => l.to));
    for (const { c, to } of byRoom.get(room) ?? []) {
      if (!links.has(to) && !((c.kind === 'teleport' || c.kind === 'hole' || c.kind === 'drop') && travelTo.has(to))) findings.push(['not-in-game', `${c.id} (${c.kind}) room ${hex(room)} -> ${hex(to)}: the core reports no door, stairs or warp from ${hex(room)} to ${hex(to)}`]);
    }
    for (const [to, how] of links) {
      if (!dataTo.has(to) && rooms.has(to)) findings.push(['missing', `room ${hex(room)} -> ${hex(to)} (${how.join(', ')}): no exitable connection in the data`]);
    }
  }
};

const auditSplitRooms = (data, findings) => {
  const screens = data.find('screen', (s) => s.gameId?.roomIndex !== undefined && s.gameId.roomIndex < 0x100);
  const byRoom = new Map();
  for (const s of screens) byRoom.set(s.gameId.roomIndex, [...(byRoom.get(s.gameId.roomIndex) ?? []), s]);
  const conns = data.find('connection', () => true);
  for (const [room, list] of byRoom) {
    if (list.length < 2) continue;
    const ids = new Set(list.map((s) => s.id));
    const inner = conns.some((c) => ids.has(c.screenId) && ids.has(data.get('connection', c.toConnectionId)?.screenId));
    if (!inner) findings.push(['split-room', `room ${hex(room)} is ${list.length} screens (${list.map((s) => s.id).join(', ')}) with no link between them`]);
  }
};

const tileKey = (c) => `${c.screenId}:${c.placement.tiles.map((t) => `${t.x},${t.y}`).sort().join(';')}`;

const auditPlacements = (data, findings) => {
  const conns = data.find('connection', () => true);
  const unplaced = conns.filter((c) => c.canExit && (c.placement?.tiles?.length ?? 0) === 0);
  const kinds = new Map();
  for (const c of unplaced) kinds.set(c.kind, (kinds.get(c.kind) ?? 0) + 1);
  findings.push(['unplaced', `${unplaced.length} exitable connections have no tile placement (${[...kinds].map(([k, n]) => `${k} ${n}`).join(', ')})`]);
  const seen = new Map();
  for (const c of conns) {
    if ((c.placement?.tiles?.length ?? 0) === 0) continue;
    const key = tileKey(c);
    if (seen.has(key)) findings.push(['same-tiles', `${seen.get(key)} and ${c.id} on ${c.screenId} use the same tiles`]);
    else seen.set(key, c.id);
  }
};

const auditEntrances = (data, mod, call, findings) => {
  const H = mod.HEAPU8;
  const p = call('WasmGetOverworldEntrances');
  const count = H[p] | (H[p + 1] << 8);
  const ids = new Set();
  for (let i = 0; i < count; i++) ids.add(H[p + 2 + i * 5 + 4]);
  const known = new Set();
  for (const c of data.find('connection', (x) => x.kind === 'entrance')) {
    const screen = data.get('screen', c.screenId);
    if (screen?.gameId?.overworldIndex === undefined) continue;
    const target = data.get('screen', data.get('connection', c.toConnectionId)?.screenId);
    const id = c.gameId?.entranceId ?? target?.gameId?.entranceId;
    if (id === undefined) findings.push(['no-entrance-id', `${c.id} on ${c.screenId}: overworld entrance with no entrance id on it or its target screen`]);
    else known.add(id);
  }
  for (const id of [...ids].sort((a, b) => a - b)) if (!known.has(id)) findings.push(['entrance-missing', `entrance ${hex(id)}: in the game's overworld table, no entrance connection in the data`]);
};

const main = async () => {
  const dir = join(homedir(), '.config', 'relic-of-the-past', 'Data', 'assets');
  const assets = process.argv.find((a) => a.endsWith('.dat')) ?? join(dir, readdirSync(dir).find((n) => n.endsWith('.dat')));
  const { data, close } = await loadData();
  const { mod, call } = await loadCore(assets);
  const findings = [];
  auditRooms(data, mod, call, findings);
  auditSplitRooms(data, findings);
  auditEntrances(data, mod, call, findings);
  auditPlacements(data, findings);
  await close();
  const groups = new Map();
  for (const [kind, text] of findings) groups.set(kind, [...(groups.get(kind) ?? []), text]);
  for (const [kind, list] of groups) {
    console.log(`\n${kind} (${list.length})`);
    for (const line of list) console.log(`  ${line}`);
  }
  const counted = findings.filter(([k]) => k !== 'unplaced').length;
  console.log(`\naudit-routes: ${counted} findings (${[...groups].filter(([k]) => k !== 'unplaced').map(([k, l]) => `${k} ${l.length}`).join(', ')})`);
};

main().then(() => process.exit(0), (e) => { console.error(`audit-routes: ${e.stack}`); process.exit(1); });
