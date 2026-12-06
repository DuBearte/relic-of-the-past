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
const EDGE = 12;
const FAR_EDGE = 52;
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
const coreLinks = (mod, call, room, warpW, warpE) => {
  const links = new Map();
  const add = (to, how) => { if (to !== room && to >= 0 && to < ROOMS) links.set(to, [...(links.get(to) ?? []), how]); };
  const H = mod.HEAPU8;
  let p = call('WasmGetRoomDoorInfo', room);
  if (H[p] === 1) {
    for (let i = 0; i < H[p + 1]; i++) {
      const o = p + 3 + i * DOOR_RECORD;
      const target = doorTarget(room, H[o], H[o + 1], H[o + 2]);
      // A west or east door in a room with warp-door tiles on that border is the warp itself.
      if ((H[o] === 2 && target === room - 1 && warpW) || (H[o] === 3 && target === room + 1 && warpE)) continue;
      add(target, `door ${['N', 'S', 'W', 'E'][H[o]]}`);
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
const roomGrid = (mod, call, room, cache) => {
  if (!cache.has(room)) {
    const p = call('WasmBuildRoomAttrGrid', room);
    cache.set(room, { grid: mod.HEAPU8.slice(p, p + 2 * LOWER) });
  }
  return cache.get(room);
};

const indoorRoom = (screen) => screen?.gameId?.roomIndex;

// Connections proven by bot:audit-verify (Link walked them); never reported again.
const proven = (() => {
  try {
    return new Set(readFileSync(join(dirname(fileURLToPath(import.meta.url)), 'audit-proven.txt'), 'utf8').split('\n').filter((l) => l && !l.startsWith('#')).map((l) => l.split(/\s+/)[0]));
  } catch { return new Set(); }
})();

// Room and area changes walked in upstream's reference playthrough (bot:ref-replay, #146).
// Each move maps to the ways the game made it (door, stairs, hole, ...; see moveKind in ref-replay.mjs).
const replayed = (() => {
  const moves = new Map();
  try {
    for (const l of readFileSync(join(dirname(fileURLToPath(import.meta.url)), 'ref-playthrough-moves.txt'), 'utf8').split('\n')) {
      if (!l || l.startsWith('#')) continue;
      const [move, kind] = l.split(/\s{2,}/);
      moves.set(move, (moves.get(move) ?? new Set()).add(kind));
    }
  } catch { /* no summary: no replay findings */ }
  return moves;
})();
// The data kinds that fit each way the game moved Link. Mirror, flute, whirlpool, respawn and story
// warps are not connections in the data, so they are not compared.
const FITS = { door: ['door', 'edge'], edge: ['edge'], stairs: ['stairs'], hole: ['hole', 'drop'], 'warp-tile': ['teleport'], entrance: ['entrance'], exit: ['entrance'] };
// The data has one screen per 8x8 overworld square; the game (and so the trace) names a 2x2 area
// by its top-left square.
const LARGE_AREAS = [0x00, 0x03, 0x05, 0x18, 0x1b, 0x1e, 0x30, 0x35].flatMap((a) => [a, a + 0x40]);
const parentArea = (i) => LARGE_AREAS.find((a) => [a, a + 1, a + 8, a + 9].includes(i)) ?? i;
// A teleport placed on a room border is a warp door (the room header's warp slots): the game moves
// Link through it the way it does through a door (#160).
const warpDoor = (data, c) => c.kind === 'teleport' && [c, data.get('connection', c.toConnectionId)].some((x) => x?.placement?.form === 'border');
const roomKey = (room) => `room ${room.toString(16).padStart(3, '0')}`;
const screenKey = (screen) => {
  if (screen?.gameId?.roomIndex !== undefined) return roomKey(screen.gameId.roomIndex);
  if (screen?.gameId?.overworldIndex !== undefined) return `area ${parentArea(screen.gameId.overworldIndex).toString(16).padStart(2, '0')}`;
  return undefined;
};

// Moves of the reference playthrough the data has no exitable connection for. Caves (0x100 and up)
// share room indexes between places, so they are not compared.
const auditReplay = (data, findings) => {
  if (replayed.size === 0) return;
  const pairs = new Map();
  for (const c of data.find('connection', (x) => x.canExit)) {
    const a = screenKey(data.get('screen', c.screenId));
    const b = screenKey(data.get('screen', data.get('connection', c.toConnectionId)?.screenId));
    if (a && b) pairs.set(`${a} -> ${b}`, [...(pairs.get(`${a} -> ${b}`) ?? []), c]);
  }
  const cave = (k) => /^room 1/.test(k);
  for (const [move, kinds] of replayed) {
    const [a, b] = move.split(' -> ');
    if (cave(a) || cave(b) || a === 'area 00' && b === 'room 104') continue;
    if (pairs.has(move)) {
      const have = pairs.get(move);
      for (const kind of kinds) {
        if (FITS[kind] && !have.some((c) => FITS[kind].includes(c.kind) || kind === 'door' && warpDoor(data, c))) {
          findings.push(['replay-wrong-kind', `${move}: the reference playthrough went by ${kind}; the data has ${have.map((c) => `${c.id} (${c.kind})`).join(', ')}`]);
        }
      }
      continue;
    }
    const area = (k) => (k.startsWith('area ') ? parseInt(k.slice(5), 16) : undefined);
    const warp = area(a) !== undefined && area(b) !== undefined && (area(a) ^ area(b)) === 0x40;
    if (warp) findings.push(['replay-world-warp', `${move}: mirror or portal between the worlds in the reference playthrough, no connection in the data`]);
    else findings.push(['replay-missing', `${move}: walked in the reference playthrough, no exitable connection in the data`]);
  }
};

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
    // The header's pit and warp slots are filled even in rooms without pits or warps. They count
    // only when the room has the tiles that use them (dungeon.c, player.c): a pit tile for slot 0,
    // warp-door tiles ((attr & 0xCF) == 0x89) on the west or east border for slots 3 and 4.
    const { grid } = roomGrid(mod, call, room, cache);
    const has = (test) => { for (let i = 0; i < 2 * LOWER; i++) if (test(grid[i], i % GRID)) return true; return false; };
    const warpTile = (a) => (a & 0xcf) === 0x89;
    const warpW = has((a, col) => col < EDGE && warpTile(a));
    const warpE = has((a, col) => col >= FAR_EDGE && warpTile(a));
    const { links, travel } = coreLinks(mod, call, room, warpW, warpE);
    if (travel[0] && has((a) => a === 0x20 || (a >= 0xb0 && a <= 0xbd))) links.set(travel[0], [...(links.get(travel[0]) ?? []), 'pit']);
    if (travel[3] && warpW) links.set(travel[3], [...(links.get(travel[3]) ?? []), 'warp W']);
    if (travel[4] && warpE) links.set(travel[4], [...(links.get(travel[4]) ?? []), 'warp E']);
    links.delete(room);
    const dataTo = new Set((byRoom.get(room) ?? []).map((l) => l.to));
    for (const { c, to } of byRoom.get(room) ?? []) {
      if (links.has(to)) continue;
      if (replayed.has(`${roomKey(room)} -> ${roomKey(to)}`)) { findings.push(['proven-by-replay', `${c.id} (${c.kind}) room ${hex(room)} -> ${hex(to)}: walked in the reference playthrough`]); continue; }
      if (proven.has(c.id)) { findings.push(['proven-by-walk', `${c.id} (${c.kind}) room ${hex(room)} -> ${hex(to)}: walked by bot:audit-verify`]); continue; }
      const neighbour = [room - 16, room + 16, room - 1, room + 1].includes(to) && (c.kind === 'edge' || c.kind === 'door');
      if (neighbour) findings.push(['edge-unconfirmed', `${c.id} (${c.kind}) room ${hex(room)} -> ${hex(to)}: no door object or stairs; an open border would need the collision grids to confirm`]);
      else if ((c.kind === 'hole' || c.kind === 'drop') && travel[0] === to) findings.push(['conditional-pit', `${c.id} (${c.kind}) room ${hex(room)} -> ${hex(to)}: the header's pit slot is ${hex(to)}, but the room has no pit tile until something opens one (a bombed or falling floor)`]);
      else if (c.kind === 'stairs' || c.kind === 'teleport') findings.push(['needs-walking-verifier', `${c.id} (${c.kind}) room ${hex(room)} -> ${hex(to)}: no staircase or warp to ${hex(to)} the core reports; some stairs between floors are not in its stair scan, so only a walk can tell (#57)`]);
      else findings.push(['not-in-game', `${c.id} (${c.kind}) room ${hex(room)} -> ${hex(to)}: the core reports no door, stairs, pit or warp from ${hex(room)} to ${hex(to)}`]);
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
  auditReplay(data, findings);
  await close();
  const groups = new Map();
  for (const [kind, text] of findings) groups.set(kind, [...(groups.get(kind) ?? []), text]);
  for (const [kind, list] of groups) {
    console.log(`\n${kind} (${list.length})`);
    for (const line of list) console.log(`  ${line}`);
  }
  const quiet = (k) => k === 'unplaced' || k === 'proven-by-walk' || k === 'proven-by-replay';
  const counted = findings.filter(([k]) => !quiet(k)).length;
  console.log(`\naudit-routes: ${counted} findings (${[...groups].filter(([k]) => !quiet(k)).map(([k, l]) => `${k} ${l.length}`).join(', ')})`);
};

main().then(() => process.exit(0), (e) => { console.error(`audit-routes: ${e.stack}`); process.exit(1); });
