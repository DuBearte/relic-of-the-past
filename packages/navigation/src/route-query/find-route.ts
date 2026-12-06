/* @layer shared-game @kind logic */
import { get } from '@rotp/game-data';
import type { ScreenId } from '@rotp/game-data';
import { buildAdjacency } from '../simulation/engine/traversal/build-adjacency';
import type { Adjacency, ScreenEdge } from '../simulation/engine/traversal/traversal.type';
import { edgeMissing } from './edge-missing';
import { reachContextOf } from './reach-context-of';
import { withAllKeys } from './with-all-keys';
import { withHeldKeys } from './with-held-keys';
import { resolveScreen } from './resolve-screen';
import { BLOCKED_EDGE_COST, CLOSED_FOR_NOW, LEAVES_BUILDING } from './find-route.constants';
import type { RouteAnswer, RouteQuery, RouteStep, Visit } from './route-query.type';

let cachedAdjacency: Adjacency | undefined;

const adjacency = (): Adjacency => {
  cachedAdjacency ??= buildAdjacency();
  return cachedAdjacency;
};

const stepsTo = (visits: Map<ScreenId, Visit>, from: ScreenId, to: ScreenId): RouteStep[] => {
  const steps: RouteStep[] = [];
  for (let cur = to; cur !== from;) {
    const via = visits.get(cur)?.via;
    if (via === undefined) break;
    steps.unshift({ from: via.screen, to: cur, connectionId: via.edge.connection.id, missing: via.missing });
    cur = via.screen;
  }
  return steps;
};

const cheapestOpen = (visits: Map<ScreenId, Visit>, done: Set<ScreenId>): ScreenId | undefined => {
  let best: ScreenId | undefined;
  for (const [screen, visit] of visits) {
    if (done.has(screen)) continue;
    if (best === undefined || visit.cost < (visits.get(best)?.cost ?? Infinity)) best = screen;
  }
  return best;
};

const search = (from: ScreenId, missingOf: (edge: ScreenEdge) => string[]): Map<ScreenId, Visit> => {
  const visits = new Map<ScreenId, Visit>([[from, { cost: 0 }]]);
  const done = new Set<ScreenId>();
  for (let cur = cheapestOpen(visits, done); cur !== undefined; cur = cheapestOpen(visits, done)) {
    done.add(cur);
    const base = visits.get(cur)?.cost ?? 0;
    for (const edge of adjacency().get(cur) ?? []) {
      const missing = missingOf(edge);
      const cost = base + 1 + (missing.length > 0 ? BLOCKED_EDGE_COST : 0);
      const to = edge.to as ScreenId;
      const known = visits.get(to);
      if (known !== undefined && known.cost <= cost) continue;
      visits.set(to, { cost, via: { screen: cur, edge, missing } });
    }
  }
  return visits;
};

const leavesBuilding = (edge: ScreenEdge): boolean => get('screen', edge.to as never)?.gameId.roomIndex === undefined;

const findRoute = (query: RouteQuery): RouteAnswer => {
  const from = resolveScreen(query.from);
  const to = resolveScreen(query.to);
  const items = new Set(query.items);
  const keys = query.keys ?? (query.smallKeys || query.bigKeys ? 'held' : 'all');
  const ctx = reachContextOf(query, items, keys);
  const keyItems = keys === 'all' ? withAllKeys(items) : withHeldKeys(items, query);
  const have = { items: keys === 'none' ? items : keyItems, checks: new Set(query.checks ?? []) };
  const closed = new Set<string>(query.closed ?? []);
  const missingOf = (edge: ScreenEdge): string[] => [
    ...edgeMissing(edge, ctx, have, keys),
    ...(query.indoors === true && leavesBuilding(edge) ? [LEAVES_BUILDING] : []),
    ...(closed.has(edge.connection.id) ? [CLOSED_FOR_NOW] : []),
  ];
  const visits = search(from, missingOf);
  const connected = visits.has(to);
  const steps = connected ? stepsTo(visits, from, to) : [];
  const missing = [...new Set(steps.flatMap((s) => s.missing))];
  return { from, to, reachable: connected && missing.length === 0, connected, steps, missing };
};

export { findRoute };
