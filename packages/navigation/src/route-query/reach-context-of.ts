/* @layer shared-game @kind logic */
import { find } from '@rotp/game-data';
import type { ItemId } from '@rotp/game-data';
import type { ReachContext } from '../simulation/requirements-map/requirements-map.type';
import { inventoryToReachTokens } from '../simulation/requirements-map/inventory-to-reach-tokens';
import type { KeyPolicy } from './route-query.type';

const reachContextOf = (items: ReadonlySet<ItemId>, events: readonly string[], keys: KeyPolicy): ReachContext => {
  const allKeys = keys === 'all';
  return {
    tokens: inventoryToReachTokens(items),
    keyAvailable: () => allKeys,
    bigKeys: new Set(allKeys ? find('dungeon', () => true).map((d) => d.id) : []),
    events: new Set(events),
  };
};

export { reachContextOf };
