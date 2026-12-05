/* @layer tooling-scripts @kind logic */
import { writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { createServer } from 'vite';

const here = dirname(fileURLToPath(import.meta.url));
const root = join(here, '..', '..');
const OUT = join(here, 'ladder.data.mjs');
const RANDOMIZER = '/packages/randomizer/src';

const PENDANTS = 0x374;
const CRYSTALS = 0x37a;
const PROGRESS = 0x3c5;
const TAGALONG = 0x3cc;
const ZELDA = 1;
const PYRAMID_FLAGS = 0x280 + 0x5b;
const PYRAMID_HOLE = 0x20;
const MODULE = 0x10;
const TRIFORCE_ROOM = 0x19;
const CREDITS = 0x1a;

const ITEM_RUNGS = {
  'Progressive Sword': { name: (n) => ['uncle\'s sword', 'Master Sword', 'tempered sword', 'golden sword'][n - 1], test: (n) => ({ at: 0x359, min: n }) },
  Lamp: { name: () => 'lamp', test: () => ({ at: 0x34a, min: 1 }) },
  Bow: { name: () => 'bow', test: () => ({ at: 0x340, min: 1 }) },
  'Green Pendant': { name: () => 'Eastern Palace pendant', test: () => ({ at: PENDANTS, mask: 0x04 }) },
  'Pegasus Boots': { name: () => 'boots', test: () => ({ at: 0x355, min: 1 }) },
  'Book of Mudora': { name: () => 'book', test: () => ({ at: 0x34e, min: 1 }) },
  'Power Glove': { name: () => 'power glove', test: () => ({ at: 0x354, min: 1 }) },
  'Blue Pendant': { name: () => 'Desert Palace pendant', test: () => ({ at: PENDANTS, mask: 0x02 }) },
  Flippers: { name: () => 'flippers', test: () => ({ at: 0x356, min: 1 }) },
  'Magic Mirror': { name: () => 'mirror', test: () => ({ at: 0x353, min: 1 }) },
  'Moon Pearl': { name: () => 'moon pearl', test: () => ({ at: 0x357, min: 1 }) },
  'Red Pendant': { name: () => 'Tower of Hera pendant', test: () => ({ at: PENDANTS, mask: 0x01 }) },
  Ether: { name: () => 'ether', test: () => ({ at: 0x348, min: 1 }) },
  Quake: { name: () => 'quake', test: () => ({ at: 0x349, min: 1 }) },
  Hammer: { name: () => 'hammer', test: () => ({ at: 0x34b, min: 1 }) },
  Bombos: { name: () => 'bombos', test: () => ({ at: 0x347, min: 1 }) },
  Shovel: { name: () => 'shovel', test: () => ({ at: 0x34c, min: 1 }) },
  Cape: { name: () => 'cape', test: () => ({ at: 0x352, min: 1 }) },
  'Progressive Ocarina': { name: () => 'flute', test: () => ({ at: 0x34c, min: 2 }) },
  Hookshot: { name: () => 'hookshot', test: () => ({ at: 0x342, min: 1 }) },
  'Titans Mitts': { name: () => 'titan\'s mitt', test: () => ({ at: 0x354, min: 2 }) },
  'Fire Rod': { name: () => 'fire rod', test: () => ({ at: 0x345, min: 1 }) },
  'Cane of Somaria': { name: () => 'cane of somaria', test: () => ({ at: 0x350, min: 1 }) },
  'Mirror Shield': { name: () => 'mirror shield', test: () => ({ at: 0x35a, min: 3 }) },
  'Red Mail': { name: () => 'Ganon\'s Tower big chest', test: () => ({ at: 0x35b, min: 2 }) },
  'Crystal 1': { name: () => 'Palace of Darkness crystal', test: () => ({ at: CRYSTALS, mask: 0x02 }) },
  'Crystal 2': { name: () => 'Swamp Palace crystal', test: () => ({ at: CRYSTALS, mask: 0x10 }) },
  'Crystal 3': { name: () => 'Skull Woods crystal', test: () => ({ at: CRYSTALS, mask: 0x40 }) },
  'Crystal 4': { name: () => 'Thieves\' Town crystal', test: () => ({ at: CRYSTALS, mask: 0x20 }) },
  'Crystal 5': { name: () => 'Ice Palace crystal', test: () => ({ at: CRYSTALS, mask: 0x04 }) },
  'Crystal 6': { name: () => 'Misery Mire crystal', test: () => ({ at: CRYSTALS, mask: 0x01 }) },
  'Crystal 7': { name: () => 'Turtle Rock crystal', test: () => ({ at: CRYSTALS, mask: 0x08 }) },
};

const STORY_RUNGS = {
  'check-102': [{ name: 'Zelda rescued', any: [{ at: TAGALONG, equals: ZELDA }, { at: PROGRESS, min: 2 }] }],
  'check-107': [{ name: 'sanctuary reached', any: [{ at: PROGRESS, min: 2 }] }],
};

const EVENT_RUNGS = {
  'check-329': { name: 'Agahnim beaten', any: [{ at: PROGRESS, min: 3 }] },
  'check-349': { name: 'Agahnim 2 beaten', any: [{ at: PYRAMID_FLAGS, mask: PYRAMID_HOLE }] },
};

const FINAL_RUNGS = [
  { name: 'Ganon beaten', check: 'check-351', any: [{ ram: MODULE, equals: TRIFORCE_ROOM }, { ram: MODULE, equals: CREDITS }] },
  { name: 'credits', check: 'check-351', any: [{ ram: MODULE, equals: CREDITS }] },
];

const loadRandomizer = async () => {
  const server = await createServer({
    root, configFile: false, logLevel: 'error', appType: 'custom',
    server: { middlewareMode: true, hmr: false, watch: null },
    optimizeDeps: { noDiscovery: true, include: [] },
  });
  const load = (path) => server.ssrLoadModule(`${RANDOMIZER}/${path}`);
  const [placement, model, fromPlacement, gates, smallKeys, world] = await Promise.all([
    load('public-api/placement/index.ts'),
    load('public-api/world-model/index.ts'),
    load('placement-availability/world-from-placement.ts'),
    load('world/events/event-gates/event-gates.constants.ts'),
    load('world/small-keys/index.ts'),
    load('world/rules/collect/index.ts'),
  ]);
  return { server, placement, model, fromPlacement, gates, smallKeys, world };
};

const reachableEvents = (world, state) => [...world.eventsByKey.values()]
  .filter((event) => !state.has(event.key) && state.canReachRegion(event.region))
  .filter((event) => { const rule = world.getEventRule(event.key); return rule === undefined || rule(state); })
  .map((event) => event.key);

const openActs = (r, state) => [...r.gates.GATE_BY_CHECK]
  .filter(([id, gate]) => !state.has(id) && (!gate.precondition || gate.precondition(state)))
  .map(([id]) => id);

const sweep = (r) => {
  const placed = r.placement.buildNormalPlacement();
  const world = r.fromPlacement.worldFromPlacement(placed, true, undefined);
  const state = r.model.createCollectionState(world);
  for (const key of r.smallKeys.fullKeyRing()) state.collect(key);
  const collected = new Set();
  const spheres = [];
  for (;;) {
    const batch = [...world.locationsByKey.keys()].filter((key) => !collected.has(key) && r.world.canCollectLocation(state, key));
    const events = [...reachableEvents(world, state), ...openActs(r, state)];
    if (batch.length === 0 && events.length === 0) break;
    spheres.push({ locations: batch, events: events.filter((e) => e in EVENT_RUNGS) });
    for (const key of batch) { collected.add(key); state.collect(world.placedItems.get(key)); }
    for (const event of events) state.collect(event);
  }
  return { world, spheres };
};

const REPEATING_ITEM = 'Progressive Sword';

const itemRung = (r, world, seen, check) => {
  const key = world.placedItems.get(check);
  const item = key === undefined ? undefined : r.model.itemKeyName(key);
  const rung = ITEM_RUNGS[item];
  if (!rung) return undefined;
  const n = (seen.get(item) ?? 0) + 1;
  seen.set(item, n);
  return n > 1 && item !== REPEATING_ITEM ? undefined : { name: rung.name(n), any: [rung.test(n)] };
};

const rungsOf = (r, { world, spheres }) => {
  const rungs = [];
  const seen = new Map();
  spheres.forEach(({ locations, events }, sphere) => {
    for (const check of locations) for (const story of STORY_RUNGS[check] ?? []) rungs.push({ name: story.name, check, sphere, any: story.any });
    for (const check of locations) {
      const rung = itemRung(r, world, seen, check);
      if (rung) rungs.push({ ...rung, check, sphere });
    }
    for (const check of events) rungs.push({ ...EVENT_RUNGS[check], check, sphere });
  });
  const last = spheres.length;
  return [...rungs, ...FINAL_RUNGS.map((rung, i) => ({ ...rung, sphere: last + i }))];
};

const hexOrNumber = (key, value) => (key === 'min' ? String(value) : `0x${value.toString(16)}`);

const renderTest = (test) => `{ ${Object.entries(test).map(([k, v]) => `${k}: ${hexOrNumber(k, v)}`).join(', ')} }`;

const renderRung = (r) => `  { name: ${JSON.stringify(r.name)}, check: '${r.check}', sphere: ${r.sphere}, any: [${r.any.map(renderTest).join(', ')}] },`;

const render = (rungs) => `/* @layer tooling-scripts @kind data */
const LADDER = [
${rungs.map(renderRung).join('\n')}
];

export { LADDER };
`;

const main = async () => {
  const r = await loadRandomizer();
  const rungs = rungsOf(r, sweep(r));
  writeFileSync(OUT, render(rungs));
  console.log(`wrote ${rungs.length} rungs to ${OUT}`);
  await r.server.close();
};

main().then(() => process.exit(0), (e) => { console.error(`ladder-gen: ${e.stack}`); process.exit(1); });
