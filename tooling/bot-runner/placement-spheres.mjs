/* @layer tooling-scripts @kind logic */
const RANDOMIZER = '/packages/randomizer/src';

const loadRandomizer = async (load) => {
  const [placement, model, fromPlacement, gates, smallKeys, world, bigKeys] = await Promise.all([
    'public-api/placement/index.ts',
    'public-api/world-model/index.ts',
    'placement-availability/world-from-placement.ts',
    'world/events/event-gates/event-gates.constants.ts',
    'world/small-keys/index.ts',
    'world/rules/collect/index.ts',
    'world/big-keys/index.ts',
  ].map((path) => load(`${RANDOMIZER}/${path}`)));
  return { placement, model, fromPlacement, gates, smallKeys, world, bigKeys };
};

const reachableEvents = (world, state) => [...world.eventsByKey.values()]
  .filter((event) => !state.has(event.key) && state.canReachRegion(event.region))
  .filter((event) => { const rule = world.getEventRule(event.key); return rule === undefined || rule(state); })
  .map((event) => event.key);

const openActs = (r, state) => [...r.gates.GATE_BY_CHECK]
  .filter(([id, gate]) => !state.has(id) && (!gate.precondition || gate.precondition(state)))
  .map(([id]) => id);

const sweepSpheres = (r) => {
  const placement = r.placement.buildNormalPlacement();
  const world = r.fromPlacement.worldFromPlacement(placement, true, undefined);
  const state = r.model.createCollectionState(world);
  for (const key of r.smallKeys.fullKeyRing()) state.collect(key);
  const collected = new Set();
  const spheres = [];
  for (;;) {
    const batch = [...world.locationsByKey.keys()].filter((key) => !collected.has(key) && r.world.canCollectLocation(state, key));
    const events = [...reachableEvents(world, state), ...openActs(r, state)];
    if (batch.length === 0 && events.length === 0) break;
    spheres.push({ locations: batch, events });
    for (const key of batch) { collected.add(key); state.collect(world.placedItems.get(key)); }
    for (const event of events) state.collect(event);
  }
  return { placement, world, spheres };
};

const sphereIndex = (spheres) => new Map(spheres.flatMap(({ locations }, i) => locations.map((key) => [key, i])));

export { loadRandomizer, sphereIndex, sweepSpheres };
