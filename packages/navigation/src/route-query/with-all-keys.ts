/* @layer shared-game @kind logic */
import { find } from '@rotp/game-data';
import type { ItemId } from '@rotp/game-data';

const withAllKeys = (items: ReadonlySet<ItemId>): Set<ItemId> => new Set([...items, ...find('item', (i) => i.category === 'key').map((i) => i.id)]);

export { withAllKeys };
