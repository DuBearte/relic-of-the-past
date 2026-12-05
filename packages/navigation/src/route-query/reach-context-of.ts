/* @layer shared-game @kind logic */
import { find } from '@rotp/game-data';
import type { ItemId } from '@rotp/game-data';
import type { ReachContext } from '../simulation/requirements-map/requirements-map.type';
import { inventoryToReachTokens } from '../simulation/requirements-map/inventory-to-reach-tokens';
import { ANY_DUNGEON } from '../simulation/dungeon-key-target';
import type { KeyTarget } from '../simulation/dungeon-key-target';
import type { KeyPolicy, RouteQuery } from './route-query.type';

const heldKey = (query: RouteQuery, dungeon: KeyTarget): boolean => {
  if (dungeon === ANY_DUNGEON) return [...(query.smallKeys?.values() ?? [])].some((n) => n > 0);
  return (query.smallKeys?.get(dungeon) ?? 0) > 0;
};

const reachContextOf = (query: RouteQuery, items: ReadonlySet<ItemId>, keys: KeyPolicy): ReachContext => {
  const allKeys = keys === 'all';
  const held = keys === 'held';
  const allDungeons = allKeys ? find('dungeon', () => true).map((d) => d.id) : [];
  return {
    tokens: inventoryToReachTokens(items),
    keyAvailable: (dungeon) => allKeys || (held && heldKey(query, dungeon)),
    bigKeys: new Set(held ? (query.bigKeys ?? []) : allDungeons),
    events: new Set(query.events ?? []),
  };
};

export { reachContextOf };
