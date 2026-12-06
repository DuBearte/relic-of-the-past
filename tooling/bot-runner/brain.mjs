/* @layer tooling-scripts @kind logic */
import { join } from 'node:path';
import { createServer } from 'vite';
import { createChooser } from './brain-chooser.mjs';
import { crossingOf } from './brain-crossings.mjs';
import { UNROUTED_COST, affordable, gameRoomOf, goToTarget, targetChecks } from './brain-targets.mjs';
import { loadRandomizer, sphereIndex, sweepSpheres } from './placement-spheres.mjs';

const TRACKER_QUERIES = 1024;
const INDOORS = 0x10000;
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


const routeTo = (route, from, check, items) => {
  try {
    const answer = route.findRoute({ from, to: check.screenId, items, keys: 'all' });
    return answer.reachable ? answer : null;
  } catch {
    return null;
  }
};

const RUPEES = 0xf362;

const rupeesOf = (mod, call) => {
  const wram = call('WasmProbeWramPtr');
  return wram === 0 ? 0 : mod.HEAPU8[wram + RUPEES] | (mod.HEAPU8[wram + RUPEES + 1] << 8);
};

const readState = (brain, mod, call) => {
  const inv = brain.inventory.inventoryToItemSet(brain.inventory.parseInventoryBuffer(mod.HEAPU8, call('WasmGetInventoryState')));
  const done = brain.flags.readCompletedChecks(mod, inv) ?? new Set();
  return { items: [...inv], done, from: whereRef(call('WasmBotWhere')), rupees: rupeesOf(mod, call) };
};

const DARK_ROOMS_NEED_LIGHT = true;

const availableChecks = ({ logic }, state) => {
  const doneLocations = new Set([...state.done].map((id) => logic.model.locationKeyOfCheck(id)).filter(Boolean));
  const held = [...state.items, ...logic.keyRing];
  const open = logic.placement.computePlacementAvailability(logic.vanilla, doneLocations, DARK_ROOMS_NEED_LIGHT, held, state.done);
  return new Map([...open].map((key) => [logic.model.checkIdOfLocation(key) ?? key, logic.sphereOf.get(key) ?? Infinity]));
};


const candidates = (brain, state, skipped) => {
  const open = availableChecks(brain, state);
  return targetChecks(brain.data)
    .filter((c) => open.has(c.id) && open.get(c.id) >= brain.minSphere && !state.done.has(c.id) && !skipped(c.id) && affordable(c, state))
    .map((c) => ({ check: c, sphere: open.get(c.id), answer: routeTo(brain.route, state.from, c, state.items) }))
    .map((c) => ({ ...c, cost: c.answer ? c.answer.steps.length : UNROUTED_COST }))
    .sort((a, b) => a.sphere - b.sphere || a.cost - b.cost);
};

const gameIdOf = (brain, step) => {
  const connection = brain.data.get('connection', step.connectionId);
  const gameId = connection?.gameId;
  if (connection?.kind !== 'entrance' || gameId?.entranceId !== undefined) return gameId;
  const entranceId = brain.data.get('screen', step.to)?.gameId?.entranceId;
  return entranceId === undefined ? gameId : { ...gameId, entranceId };
};

const steerToward = (brain, call, answer, blocked) => {
  for (const step of answer.steps) step.gameId = gameIdOf(brain, step);
  const screens = answer.steps.map((step) => gameRoomOf(brain.data.get('screen', step.from)));
  const next = answer.steps.map((step) => gameRoomOf(brain.data.get('screen', step.to)));
  for (let i = answer.steps.length - 1; i >= 0; i--) {
    const hop = crossingOf(brain, answer.steps[i], screens[i], next[i]);
    if (hop === undefined || blocked.has(`${screens[i]}:${hop.label}`)) continue;
    if (call('WasmBotGoToward', screens[i], hop.index, hop.type, hop.near, hop.toRoom ?? -1) === 1) return { room: screens[i], label: hop.label };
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

const enableBrain = async ({ root, mod, call, cheatsOn, log }) => {
  const brain = await loadBrain(root);
  call('WasmSetGateWord', 3, call('WasmGetGateWord', 3) | TRACKER_QUERIES);
  for (const cheat of FREE_HOOKS) if (!cheatsOn.has(cheat)) call('WasmBotSetCheat', cheat, 0);
  call('WasmBotSetHostPicksChecks', 1);
  brain.minSphere = 0;
  return { chooser: createChooser({ brain, mod, call, log, readState, candidates, steer, goToTarget }), setMinSphere: (sphere) => { brain.minSphere = sphere; }, close: () => brain.server.close(), brain, readState: () => readState(brain, mod, call) };
};

const startBrain = async ({ root, mod, call, opts, log, framesFirst, print = console.log }) => {
  const cheatsOn = new Set(opts.cheats.filter((c) => c.endsWith('=on')).map((c) => c.split('=')[0]));
  call('WasmBotRunFrames', framesFirst);
  return enableBrain({ root, mod, call, cheatsOn, log: (line) => { log.push(line); print(line); } });
};

export { startBrain };
