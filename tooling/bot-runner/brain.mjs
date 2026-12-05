/* @layer tooling-scripts @kind logic */
import { join } from 'node:path';
import { createServer } from 'vite';

const NODE_CHEST = 2;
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

const routeCost = (route, from, check, items) => {
  try {
    const answer = route.findRoute({ from, to: check.screenId, items, keys: 'all' });
    return answer.reachable ? answer.steps.length : null;
  } catch {
    return null;
  }
};

const readState = (brain, mod, call) => {
  const inv = brain.inventory.inventoryToItemSet(brain.inventory.parseInventoryBuffer(mod.HEAPU8, call('WasmGetInventoryState')));
  const done = brain.flags.readCompletedChecks(mod, inv) ?? new Set();
  return { items: [...inv], done, from: whereRef(call('WasmBotWhere')) };
};

const allowed = (brain, state, check) => !check.requirements || brain.data.evaluateRequirement(check.requirements, new Set(state.items), state.done);

const candidates = (brain, state, skip) => chestChecks(brain.data)
  .filter((c) => !state.done.has(c.id) && !skip.has(c.id) && allowed(brain, state, c))
  .map((c) => ({ check: c, cost: routeCost(brain.route, state.from, c, state.items) }))
  .filter((c) => c.cost !== null)
  .sort((a, b) => a.cost - b.cost);

const createChooser = (brain, mod, call, log) => {
  const skip = new Set();
  let current = null;
  let chunks = 0;
  let idleSaid = false;
  const pick = () => {
    const state = readState(brain, mod, call);
    for (const { check, cost } of candidates(brain, state, skip)) {
      const { roomId, chestIndex } = check.gameId;
      if (call('WasmBotGoTo', roomId, chestIndex, NODE_CHEST) !== 1) { skip.add(check.id); continue; }
      log(`[brain] going to ${check.name} (room ${roomId.toString(16)} chest ${chestIndex}), ${cost} screens away`);
      current = check;
      chunks = 0;
      idleSaid = false;
      return;
    }
    current = null;
    if (!idleSaid) log('[brain] no reachable chest the bot has mapped; the bot explores on its own');
    idleSaid = true;
  };
  const tick = () => {
    if (current && call('WasmBotGoToActive') === 1) {
      chunks++;
      if (chunks < GIVE_UP_AFTER_CHUNKS) return;
      log(`[brain] giving up on ${current.name}`);
      skip.add(current.id);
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
