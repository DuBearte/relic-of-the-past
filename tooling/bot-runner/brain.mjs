/* @layer tooling-scripts @kind logic */
import { join } from 'node:path';
import { createServer } from 'vite';
import { loadRandomizer, sphereIndex, sweepSpheres } from './placement-spheres.mjs';

const NODE_CHEST = 2;
const NODE_TRANSITION = 3;
const GOTO_ENTRANCE = 0x80;
const GAME_ROOM_OW = 0x8000;
const DIR = { U: 1, D: 2, L: 3, R: 4 };
const TRACKER_QUERIES = 1024;
const INDOORS = 0x10000;
const GIVE_UP_AFTER_CHUNKS = 15;
const UNPLANNED_CHUNK_WEIGHT = 5;
const RETRY_AFTER_CHUNKS = 40;
const EXPLORE_AFTER_GIVING_UP = 10;
const FREE_HOOKS = ['hammer', 'gloves', 'lamp', 'hookshot', 'seed_read'];

const loadBrain = async (root) => {
  const server = await createServer({
    root, configFile: false, logLevel: 'error', appType: 'custom',
    server: { middlewareMode: true, hmr: false, watch: null },
    optimizeDeps: { noDiscovery: true, include: [] },
  });
  const load = (path) => server.ssrLoadModule(join('/', path));
  const [route, flags, inventory, data] = await Promise.all([
    load('packages/navigation/src/route-query/index.ts'),
    load('packages/navigation/src/tracker/flag-polling/index.ts'),
    load('packages/navigation/src/tracker/inventory/index.ts'),
    load('packages/game-data/src/index.ts'),
  ]);
  const crossings = await load('packages/navigation/src/route-query/edge-crossing-runs.ts');
  const randomizer = await loadRandomizer((path) => server.ssrLoadModule(path));
  const { placement, spheres } = sweepSpheres(randomizer);
  return { server, route, flags, inventory, data, crossings, logic: { ...randomizer, vanilla: placement, sphereOf: sphereIndex(spheres), keyRing: [...randomizer.smallKeys.fullKeyRing(), ...randomizer.bigKeys.BIG_KEY_ITEMS] } };
};

const whereRef = (where) => ((where & INDOORS) !== 0 ? `room:${where & 0xffff}` : `ow:${where & 0xff}`);

const chestChecks = (data) => data.find('check', (c) => c.gameId?.roomId !== undefined && c.gameId?.chestIndex !== undefined && c.screenId !== undefined);

const routeTo = (route, from, check, items) => {
  try {
    const answer = route.findRoute({ from, to: check.screenId, items, keys: 'all' });
    return answer.reachable ? answer : null;
  } catch {
    return null;
  }
};

const gameRoomOf = (screen) => {
  if (screen?.gameId?.roomIndex !== undefined) return screen.gameId.roomIndex;
  if (screen?.gameId?.overworldIndex !== undefined) return GAME_ROOM_OW | screen.gameId.overworldIndex;
  return undefined;
};

const gridDir = (dx, dy) => {
  if (Math.abs(dx) >= Math.abs(dy) && dx !== 0) return dx > 0 ? DIR.R : DIR.L;
  if (dy !== 0) return dy > 0 ? DIR.D : DIR.U;
  return undefined;
};

const dirBetween = (a, b) => {
  if (a === undefined || b === undefined || ((a ^ b) & GAME_ROOM_OW) !== 0) return undefined;
  const width = (a & GAME_ROOM_OW) !== 0 ? 8 : 16;
  const pa = a & 0x7fff, pb = b & 0x7fff;
  return gridDir((pb % width) - (pa % width), Math.floor(pb / width) % 8 - Math.floor(pa / width) % 8);
};

const readState = (brain, mod, call) => {
  const inv = brain.inventory.inventoryToItemSet(brain.inventory.parseInventoryBuffer(mod.HEAPU8, call('WasmGetInventoryState')));
  const done = brain.flags.readCompletedChecks(mod, inv) ?? new Set();
  return { items: [...inv], done, from: whereRef(call('WasmBotWhere')) };
};

const DARK_ROOMS_NEED_LIGHT = true;

const availableChecks = ({ logic }, state) => {
  const doneLocations = new Set([...state.done].map((id) => logic.model.locationKeyOfCheck(id)).filter(Boolean));
  const held = [...state.items, ...logic.keyRing];
  const open = logic.placement.computePlacementAvailability(logic.vanilla, doneLocations, DARK_ROOMS_NEED_LIGHT, held, state.done);
  return new Map([...open].map((key) => [logic.model.checkIdOfLocation(key) ?? key, logic.sphereOf.get(key) ?? Infinity]));
};

const UNROUTED_COST = 1000;

const candidates = (brain, state, skipped) => {
  const open = availableChecks(brain, state);
  return chestChecks(brain.data)
    .filter((c) => open.has(c.id) && !state.done.has(c.id) && !skipped(c.id))
    .map((c) => ({ check: c, sphere: open.get(c.id), answer: routeTo(brain.route, state.from, c, state.items) }))
    .map((c) => ({ ...c, cost: c.answer ? c.answer.steps.length : UNROUTED_COST }))
    .sort((a, b) => a.sphere - b.sphere || a.cost - b.cost);
};

const DIR_NAMES = ['', 'U', 'D', 'L', 'R'];

const CELL_PX = 0x200;
const DARK_WORLD_Y = 0x1000;
const TILE_PX = 8;

const cellOrigin = (cell) => ({ x: (cell & 7) * CELL_PX, y: ((cell >> 3) & 7) * CELL_PX + (cell >= 0x40 ? DARK_WORLD_Y : 0) });

const crossingNear = (brain, from, to, dir) => {
  const runs = brain.crossings.edgeCrossingRuns(from & 0x7f, to & 0x7f);
  const run = runs?.find(([, , requirement]) => requirement === '') ?? runs?.[0];
  if (!run) return -1;
  const mid = Math.floor((run[0] + run[1]) / 2) * TILE_PX + TILE_PX / 2;
  const origin = cellOrigin(from & 0x7f);
  return dir === DIR.U || dir === DIR.D ? origin.x + mid : origin.y + mid;
};

const crossingOf = (brain, step, from, to) => {
  const entrance = step.entranceId;
  if (entrance !== undefined && entrance !== null && from !== undefined && (from & GAME_ROOM_OW) !== 0) return { index: entrance, type: GOTO_ENTRANCE, near: -1, label: `entrance ${entrance.toString(16)}` };
  const dir = dirBetween(from, to);
  if (dir === undefined) return undefined;
  const near = (from & GAME_ROOM_OW) !== 0 ? crossingNear(brain, from, to, dir) : -1;
  return { index: dir, type: NODE_TRANSITION, near, label: `going ${DIR_NAMES[dir]}${near >= 0 ? ` near ${near.toString(16)}` : ''}` };
};

const steerToward = (brain, call, answer, blocked) => {
  for (const step of answer.steps) step.entranceId = brain.data.get('connection', step.connectionId)?.gameId?.entranceId;
  const screens = answer.steps.map((step) => gameRoomOf(brain.data.get('screen', step.from)));
  const next = answer.steps.map((step) => gameRoomOf(brain.data.get('screen', step.to)));
  for (let i = answer.steps.length - 1; i >= 0; i--) {
    const hop = crossingOf(brain, answer.steps[i], screens[i], next[i]);
    if (hop === undefined || blocked.has(`${screens[i]}:${hop.label}`)) continue;
    if (call('WasmBotGoToNear', screens[i], hop.index, hop.type, hop.near) === 1) return { room: screens[i], label: hop.label };
  }
  return null;
};

const createBackoff = () => {
  const entries = new Map();
  let clock = 0;
  let resumeAt = 0;
  return {
    tick: () => { clock++; },
    ready: () => clock >= resumeAt,
    skipped: (id) => {
      const entry = entries.get(id);
      return entry !== undefined && clock < entry.at + RETRY_AFTER_CHUNKS * 2 ** (entry.fails - 1);
    },
    fail: (id) => {
      entries.set(id, { at: clock, fails: (entries.get(id)?.fails ?? 0) + 1 });
      resumeAt = clock + EXPLORE_AFTER_GIVING_UP;
    },
  };
};

const goToChest = (call, log, options) => {
  for (const { check, cost } of options) {
    const { roomId, chestIndex } = check.gameId;
    if (call('WasmBotGoTo', roomId, chestIndex, NODE_CHEST) !== 1) continue;
    const away = cost === UNROUTED_COST ? 'on the bot\'s map, no dataset route' : `${cost} screens away`;
    log(`[brain] going to ${check.name} (room ${roomId.toString(16)} chest ${chestIndex}), ${away}`);
    return check;
  }
  return null;
};

const steer = ({ brain, call, log, blocked }, options) => {
  for (const { check, answer } of options) {
    if (answer === null) continue;
    const toward = steerToward(brain, call, answer, blocked);
    if (!toward) continue;
    log(`[brain] heading for ${check.name}: through ${toward.room.toString(16)}, ${toward.label}`);
    return { ...check, steering: `${toward.room}:${toward.label}` };
  }
  return null;
};

const createChooser = (brain, mod, call, log) => {
  const backoff = createBackoff();
  const blocked = new Set();
  let current = null;
  let chunks = 0;
  let idleSaid = false;
  const pick = () => {
    const state = readState(brain, mod, call);
    const options = candidates(brain, state, backoff.skipped);
    current = goToChest(call, log, options) ?? steer({ brain, call, log, blocked }, options);
    chunks = 0;
    if (current) idleSaid = false;
    else if (!idleSaid) log(`[brain] nothing to go for from ${state.from} (${options.length} unopened chests); the bot explores on its own`);
    if (!current) idleSaid = true;
  };
  const settle = () => {
    const status = call('WasmBotGoToActive');
    if (status !== 0) {
      chunks += status === 1 ? 1 : UNPLANNED_CHUNK_WEIGHT;
      if (chunks < GIVE_UP_AFTER_CHUNKS) return false;
      log(`[brain] giving up on ${current.name}`);
      call('WasmBotGoToCancel');
      if (current.steering) blocked.add(current.steering);
      backoff.fail(current.id);
      return true;
    }
    if (!current.steering && !readState(brain, mod, call).done.has(current.id)) backoff.fail(current.id);
    return true;
  };
  const tick = () => {
    backoff.tick();
    if (current && !settle()) return;
    current = null;
    if (backoff.ready()) pick();
  };
  return { tick };
};

const enableBrain = async ({ root, mod, call, cheatsOn, log }) => {
  const brain = await loadBrain(root);
  call('WasmSetGateWord', 3, call('WasmGetGateWord', 3) | TRACKER_QUERIES);
  for (const cheat of FREE_HOOKS) if (!cheatsOn.has(cheat)) call('WasmBotSetCheat', cheat, 0);
  call('WasmBotSetHostPicksChecks', 1);
  return { chooser: createChooser(brain, mod, call, log), close: () => brain.server.close(), brain, readState: () => readState(brain, mod, call) };
};

const startBrain = async ({ root, mod, call, opts, log, framesFirst, print = console.log }) => {
  const cheatsOn = new Set(opts.cheats.filter((c) => c.endsWith('=on')).map((c) => c.split('=')[0]));
  call('WasmBotRunFrames', framesFirst);
  return enableBrain({ root, mod, call, cheatsOn, log: (line) => { log.push(line); print(line); } });
};

export { startBrain };
