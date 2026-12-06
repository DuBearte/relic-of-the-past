/* @layer tooling-scripts @kind logic */
import { join } from 'node:path';
import { createServer } from 'vite';
import { createChooser } from './brain-chooser.mjs';
import { crossingOf } from './brain-crossings.mjs';
import { UNROUTED_COST, affordable, gameRoomOf, goToTarget, targetChecks } from './brain-targets.mjs';
import { loadRandomizer, sphereIndex, sweepSpheres } from './placement-spheres.mjs';

const TRACKER_QUERIES = 1024;
// The brain reads the story from game memory (rupees, follower, progress), which the core only
// hands out with the developer tools on. Without them a replay under `pnpm bot:run --brain`
// read nothing and took Zelda for delivered.
const DEVELOPER_TOOLS = 0x40000000;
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


const routeTo = (route, state, check) => {
  try {
    const answer = route.findRoute({ from: state.from, to: check.screenId, items: state.items, keys: 'all', indoors: state.escorting, closed: state.closed });
    return answer.reachable ? answer : null;
  } catch {
    return null;
  }
};

const RUPEES = 0xf362;

// Zelda follows Link (the save's follower byte): outdoors she leaves him and waits in her cell
// again, so routes stay under a roof until she is delivered.
const FOLLOWER = 0xf3cc;
const FOLLOWER_ZELDA = 1;

const PROGRESS = 0xf3c5;
const ZELDA_DELIVERED = 2;
// The throne room's mantle covers the way down to the sewers until Zelda helps push it aside.
const MANTLE_CONNECTIONS = ['connection-1376', 'connection-221'];

const story = (mod, call) => {
  const wram = call('WasmProbeWramPtr');
  const escorting = wram !== 0 && mod.HEAPU8[wram + FOLLOWER] === FOLLOWER_ZELDA;
  const mantleMoved = escorting || (wram !== 0 && mod.HEAPU8[wram + PROGRESS] >= ZELDA_DELIVERED);
  return { escorting, delivered: wram === 0 || mod.HEAPU8[wram + PROGRESS] >= ZELDA_DELIVERED, closed: mantleMoved ? [] : MANTLE_CONNECTIONS };
};

// The opening: the Sanctuary is where Zelda is taken, so it is no target before she follows Link.
// While she does it comes first. The only other targets then are checks in the room Link stands
// in (the sewer's key chest, beside the locked door): anything further would walk her round the
// castle for a chest.
const SANCTUARY_CHECK = 'check-107';

const fitsTheStory = (state, check) => state.delivered || state.escorting || check.id !== SANCTUARY_CHECK;

const escortOrder = (a, b) => (b.check.id === SANCTUARY_CHECK) - (a.check.id === SANCTUARY_CHECK) || a.cost - b.cost;

const rupeesOf = (mod, call) => {
  const wram = call('WasmProbeWramPtr');
  return wram === 0 ? 0 : mod.HEAPU8[wram + RUPEES] | (mod.HEAPU8[wram + RUPEES + 1] << 8);
};

const readState = (brain, mod, call) => {
  const inv = brain.inventory.inventoryToItemSet(brain.inventory.parseInventoryBuffer(mod.HEAPU8, call('WasmGetInventoryState')));
  const done = brain.flags.readCompletedChecks(mod, inv) ?? new Set();
  return { items: [...inv], done, from: whereRef(call('WasmBotWhere')), rupees: rupeesOf(mod, call), ...story(mod, call) };
};

const DARK_ROOMS_NEED_LIGHT = true;

const availableChecks = ({ logic }, state) => {
  const doneLocations = new Set([...state.done].map((id) => logic.model.locationKeyOfCheck(id)).filter(Boolean));
  const held = [...state.items, ...logic.keyRing];
  const open = logic.placement.computePlacementAvailability(logic.vanilla, doneLocations, DARK_ROOMS_NEED_LIGHT, held, state.done);
  return new Map([...open].map((key) => [logic.model.checkIdOfLocation(key) ?? key, logic.sphereOf.get(key) ?? Infinity]));
};


// The dungeon of each underworld room, from its screen's palace index (or a connection's dungeon).
let dungeonOfRoom;
const dungeonAt = (brain, from) => {
  if (!dungeonOfRoom) {
    dungeonOfRoom = new Map();
    const byPalace = new Map(brain.data.find('dungeon', (d) => d.gameId?.palaceIndex !== undefined).map((d) => [d.gameId.palaceIndex, d.id]));
    for (const screen of brain.data.find('screen', (x) => x.gameId?.roomIndex !== undefined && x.gameId?.palaceIndex !== undefined)) {
      dungeonOfRoom.set(screen.gameId.roomIndex, byPalace.get(screen.gameId.palaceIndex));
    }
    for (const c of brain.data.find('connection', (x) => x.dungeonId !== undefined)) {
      const room = brain.data.get('screen', c.screenId)?.gameId?.roomIndex;
      if (room !== undefined && !dungeonOfRoom.has(room)) dungeonOfRoom.set(room, c.dungeonId);
    }
  }
  const m = /^room:(\d+)$/.exec(from);
  return m ? dungeonOfRoom.get(Number(m[1])) : undefined;
};

const CLOSE_STEPS = 2;

const candidates = (brain, state, skipped) => {
  const open = availableChecks(brain, state);
  // Inside a dungeon, its own checks come first, whatever their sphere: finish the dungeon (its
  // big chest, then its boss) before walking out for an earlier sphere's chest elsewhere (#139).
  const here = dungeonAt(brain, state.from);
  const away = (c) => (here !== undefined && c.check.dungeonId === here ? 0 : 1);
  // A check a step or two away comes before an earlier sphere's elsewhere: with the pendant, Link
  // stood outside Sahasrahla's hut and walked to Kakariko for chests he then gave up on (#175).
  const close = (c) => (c.cost <= CLOSE_STEPS ? 0 : 1);
  // A ladder started from a checkpoint skips checks of earlier spheres, but not inside a dungeon
  // that still has a check at or past that sphere: the Desert Palace's Big Chest (sphere 7) needs
  // its Big Key Chest (an earlier sphere), so without it the brain tried the Big Chest alone,
  // gave up, and had nothing left (#97).
  const unopened = targetChecks(brain.data).filter((c) => open.has(c.id) && !state.done.has(c.id));
  const late = new Set(unopened.filter((c) => open.get(c.id) >= brain.minSphere && c.dungeonId !== undefined).map((c) => c.dungeonId));
  return unopened
    .filter((c) => (open.get(c.id) >= brain.minSphere || late.has(c.dungeonId)) && !skipped(c.id) && affordable(c, state) && fitsTheStory(state, c))
    .map((c) => ({ check: c, sphere: open.get(c.id), answer: routeTo(brain.route, state, c) }))
    .map((c) => ({ ...c, cost: c.answer ? c.answer.steps.length : UNROUTED_COST }))
    .filter((c) => !state.escorting || c.check.id === SANCTUARY_CHECK || c.cost === 0)
    .sort(state.escorting ? escortOrder : (a, b) => away(a) - away(b) || close(a) - close(b) || a.sphere - b.sphere || a.cost - b.cost);
};

const gameIdOf = (brain, step) => {
  const connection = brain.data.get('connection', step.connectionId);
  const gameId = connection?.gameId;
  if (connection?.kind !== 'entrance' || gameId?.entranceId !== undefined) return gameId;
  const entranceId = brain.data.get('screen', step.to)?.gameId?.entranceId;
  return entranceId === undefined ? gameId : { ...gameId, entranceId };
};

const HOLD_AFTER_EXIT = process.env.BOT_HOLD_AFTER_EXIT === '1';

const steerToward = (brain, call, answer, blocked, check, all) => {
  for (const step of answer.steps) step.gameId = gameIdOf(brain, step);
  const screens = answer.steps.map((step) => gameRoomOf(brain.data.get('screen', step.from)));
  const next = answer.steps.map((step) => gameRoomOf(brain.data.get('screen', step.to)));
  // A step onto a dataset screen with no game area (East Dark World stands for several areas):
  // head for the next screen of the route in the same world that has one.
  const OW_WORLD = 0x8000 | 0x40; // overworld bit and dark-world bit
  for (let i = 0; i < next.length; i++) {
    if (next[i] !== undefined || screens[i] === undefined || (screens[i] & 0x8000) === 0) continue;
    next[i] = next.slice(i + 1).find((to) => to !== undefined && (to & OW_WORLD) === (screens[i] & OW_WORLD));
  }
  // Nor is another place's check while one of the dungeon's own has a route: from the Ice
  // Palace's entrance its Compass Chest is down a staircase the bot has not seen yet, and the brain
  // walked Link out (mid-fight with the Freezor) for Agahnim's Tower instead (#171).
  const inside = screens[0] !== undefined && (screens[0] & 0x8000) === 0 ? dungeonAt(brain, `room:${screens[0]}`) : undefined;
  const leaves = inside !== undefined && next.some((to) => to !== undefined && (to & 0x8000) !== 0);
  if (leaves && check.dungeonId !== inside && all.some((o) => o.check.dungeonId === inside && o.answer)) return null;
  for (let i = answer.steps.length - 1; i >= 0; i--) {
    const hop = crossingOf(brain, answer.steps[i], screens[i], next[i]);
    if (hop === undefined || blocked.has(`${screens[i]}:${hop.label}`)) continue;
    // A dungeon's own check is not worth walking out for: from the Eastern Palace's entrance the
    // route to its Map Chest leaves and comes back in, and taking it cost the pendant (#171).
    const leaving = hop.toRoom !== undefined && (hop.toRoom & 0x8000) !== 0 ? dungeonAt(brain, `room:${screens[i]}`) : undefined;
    if (leaving !== undefined && check.dungeonId === leaving) continue;
    // Out of a dungeon with no check of it left to go for (its boss included), the bot is not to
    // walk back in on its own before the next request. Opt-in (BOT_HOLD_AFTER_EXIT=1) until it stops
    // costing the eastern-palace ladder its pendant: there the brain's first pick, before the palace's
    // own chests are candidates, walks out, and the bot's walk back in is what finds the boss (#171).
    const hold = HOLD_AFTER_EXIT && leaving !== undefined && !all.some((o) => o.check.dungeonId === leaving);
    if (process.env.BOT_HOLD_DEBUG && hold) console.error(`[hold] leaving ${leaving} from ${screens[i].toString(16)} for ${check.name}; options ${all.length}: ${[...new Set(all.map((o) => o.check.dungeonId))].join(' ')}`);
    call('WasmBotSetHoldAfterExit', hold ? 1 : 0);
    if (call('WasmBotGoToward', screens[i], hop.index, hop.type, hop.near, hop.toRoom ?? -1) === 1) return { room: screens[i], label: hop.label };
  }
  return null;
};

const steer = ({ brain, call, log, blocked, all }, options) => {
  for (const { check, answer } of options) {
    if (answer === null) continue;
    const toward = steerToward(brain, call, answer, blocked, check, all ?? options);
    if (!toward) continue;
    log(`[brain] heading for ${check.name}: through ${toward.room.toString(16)}, ${toward.label}`);
    return { ...check, steering: `${toward.room}:${toward.label}` };
  }
  return null;
};

const enableBrain = async ({ root, mod, call, cheatsOn, log }) => {
  const brain = await loadBrain(root);
  call('WasmSetGateWord', 0, call('WasmGetGateWord', 0) | DEVELOPER_TOOLS);
  call('WasmSetGateWord', 3, call('WasmGetGateWord', 3) | TRACKER_QUERIES);
  for (const cheat of FREE_HOOKS) if (!cheatsOn.has(cheat)) call('WasmBotSetCheat', cheat, 0);
  call('WasmBotSetHostPicksChecks', 1);
  brain.minSphere = 0;
  return { chooser: createChooser({ brain, mod, call, log, readState, candidates, steer, goToTarget, dungeonAt }), setMinSphere: (sphere) => { brain.minSphere = sphere; }, close: () => brain.server.close(), brain, readState: () => readState(brain, mod, call) };
};

const startBrain = async ({ root, mod, call, opts, log, framesFirst, print = console.log }) => {
  const cheatsOn = new Set(opts.cheats.filter((c) => c.endsWith('=on')).map((c) => c.split('=')[0]));
  call('WasmBotRunFrames', framesFirst);
  return enableBrain({ root, mod, call, cheatsOn, log: (line) => { log.push(line); print(line); } });
};

export { startBrain };
