/* @layer tooling-scripts @kind logic */
import { join } from 'node:path';
import { createServer } from 'vite';

const NODE_CHEST = 2;
const NODE_TRANSITION = 3;
const GOTO_ENTRANCE = 0x80;
const GAME_ROOM_OW = 0x8000;
const DIR = { U: 1, D: 2, L: 3, R: 4 };
const TRACKER_QUERIES = 1024;
const INDOORS = 0x10000;
const GIVE_UP_AFTER_CHUNKS = 15;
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
  return { server, route, flags, inventory, data };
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

const allowed = (brain, state, check) => !check.requirements || brain.data.evaluateRequirement(check.requirements, new Set(state.items), state.done);

const candidates = (brain, state, skip) => chestChecks(brain.data)
  .filter((c) => !state.done.has(c.id) && !skip.has(c.id) && allowed(brain, state, c))
  .map((c) => ({ check: c, answer: routeTo(brain.route, state.from, c, state.items) }))
  .filter((c) => c.answer !== null)
  .map((c) => ({ ...c, cost: c.answer.steps.length }))
  .sort((a, b) => a.cost - b.cost);

const DIR_NAMES = ['', 'U', 'D', 'L', 'R'];

const crossingOf = (step, from, to) => {
  const entrance = step.connectionId && step.entranceId;
  if (entrance !== undefined && entrance !== null && from !== undefined && (from & GAME_ROOM_OW) !== 0) return { index: entrance, type: GOTO_ENTRANCE, label: `entrance ${entrance.toString(16)}` };
  const dir = dirBetween(from, to);
  return dir === undefined ? undefined : { index: dir, type: NODE_TRANSITION, label: `going ${DIR_NAMES[dir]}` };
};

const steerToward = (brain, call, answer, blocked) => {
  for (const step of answer.steps) step.entranceId = brain.data.get('connection', step.connectionId)?.gameId?.entranceId;
  const screens = answer.steps.map((step) => gameRoomOf(brain.data.get('screen', step.from)));
  const next = answer.steps.map((step) => gameRoomOf(brain.data.get('screen', step.to)));
  for (let i = answer.steps.length - 1; i >= 0; i--) {
    const hop = crossingOf(answer.steps[i], screens[i], next[i]);
    if (hop === undefined || blocked.has(`${screens[i]}:${hop.label}`)) continue;
    if (call('WasmBotGoTo', screens[i], hop.index, hop.type) === 1) return { room: screens[i], label: hop.label };
  }
  return null;
};

const createChooser = (brain, mod, call, log) => {
  const skip = new Set();
  const blocked = new Set();
  let current = null;
  let chunks = 0;
  let idleSaid = false;
  const steer = (options) => {
    for (const { check, answer } of options) {
      const toward = steerToward(brain, call, answer, blocked);
      if (!toward) continue;
      log(`[brain] heading for ${check.name}: through ${toward.room.toString(16)}, ${toward.label}`);
      current = { ...check, steering: `${toward.room}:${toward.label}` };
      chunks = 0;
      return true;
    }
    return false;
  };
  const pick = () => {
    const state = readState(brain, mod, call);
    const options = candidates(brain, state, skip);
    for (const { check, cost } of options) {
      const { roomId, chestIndex } = check.gameId;
      if (call('WasmBotGoTo', roomId, chestIndex, NODE_CHEST) !== 1) { skip.add(check.id); continue; }
      log(`[brain] going to ${check.name} (room ${roomId.toString(16)} chest ${chestIndex}), ${cost} screens away`);
      current = check;
      chunks = 0;
      idleSaid = false;
      return;
    }
    if (steer(options)) return;
    current = null;
    if (!idleSaid) log('[brain] no reachable chest the bot has mapped; the bot explores on its own');
    idleSaid = true;
  };
  const tick = () => {
    if (current && call('WasmBotGoToActive') === 1) {
      chunks++;
      if (chunks < GIVE_UP_AFTER_CHUNKS) return;
      log(`[brain] giving up on ${current.name}`);
      if (current.steering) blocked.add(current.steering);
      else skip.add(current.id);
    }
    pick();
  };
  return { tick };
};

const enableBrain = async ({ root, mod, call, cheatsOn, log }) => {
  const brain = await loadBrain(root);
  call('WasmSetGateWord', 3, call('WasmGetGateWord', 3) | TRACKER_QUERIES);
  for (const cheat of FREE_HOOKS) if (!cheatsOn.has(cheat)) call('WasmBotSetCheat', cheat, 0);
  call('WasmBotSetHostPicksChecks', 1);
  return { chooser: createChooser(brain, mod, call, log), close: () => brain.server.close() };
};

const startBrain = async ({ root, mod, call, opts, log, framesFirst }) => {
  const cheatsOn = new Set(opts.cheats.filter((c) => c.endsWith('=on')).map((c) => c.split('=')[0]));
  call('WasmBotRunFrames', framesFirst);
  return enableBrain({ root, mod, call, cheatsOn, log: (line) => { log.push(line); console.log(line); } });
};

export { startBrain };
