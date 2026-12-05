/* @layer shared-game @kind logic */
import { find } from '@rotp/game-data';
import type { DungeonRecord, ItemId } from '@rotp/game-data';
import type { RouteQuery } from './route-query.type';

const heldKeyItems = (query: RouteQuery, dungeon: DungeonRecord): ItemId[] => {
  const keys: (ItemId | null)[] = [];
  if ((query.smallKeys?.get(dungeon.id) ?? 0) > 0) keys.push(dungeon.items.smallKey);
  if (query.bigKeys?.has(dungeon.id)) keys.push(dungeon.items.bigKey);
  return keys.filter((k): k is ItemId => k !== null);
};

const withHeldKeys = (items: ReadonlySet<ItemId>, query: RouteQuery): Set<ItemId> =>
  new Set([...items, ...find('dungeon', () => true).flatMap((d) => heldKeyItems(query, d))]);

export { withHeldKeys };
