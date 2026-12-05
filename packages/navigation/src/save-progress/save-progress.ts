/* @layer shared-game @kind logic */
import { slotBlockOffset } from '@rotp/game-core';
import { find } from '@rotp/game-data';
import type { DungeonId, DungeonRecord } from '@rotp/game-data';
import { offlineCompletedChecks } from '../save-file/offline-progress';
import { BIG_KEY_BITS } from '../tracker/item-ids';
import { BIG_KEYS_WORD, SHARED_CASTLE_KEYS, SMALL_KEYS_BASE } from './save-progress.constants';
import type { SaveProgress } from './save-progress.type';

const byte = (sram: Uint8Array, at: number): number => sram[at] ?? 0;

const smallKeysOf = (sram: Uint8Array, base: number, dungeon: DungeonRecord): number => {
  const palace = dungeon.gameId.palaceIndex ?? 0;
  const own = byte(sram, base + SMALL_KEYS_BASE + palace / 2);
  return palace === 0 ? Math.max(own, byte(sram, base + SHARED_CASTLE_KEYS)) : own;
};

const hasBigKey = (word: number, dungeon: DungeonRecord): boolean =>
  BIG_KEY_BITS.some(([mask, item]) => item === dungeon.items.bigKey && (word & mask) !== 0);

const saveProgress = (sram: Uint8Array, slot = 0, isArmed: (checkId: string) => boolean = () => false): SaveProgress | null => {
  const base = slotBlockOffset(sram, slot);
  const doneChecks = offlineCompletedChecks(sram, slot, isArmed);
  if (base === null || doneChecks === null) return null;
  const word = byte(sram, base + BIG_KEYS_WORD) | (byte(sram, base + BIG_KEYS_WORD + 1) << 8);
  const smallKeys = new Map<DungeonId, number>();
  const bigKeys = new Set<DungeonId>();
  for (const dungeon of find('dungeon', (d) => d.gameId.palaceIndex !== undefined)) {
    smallKeys.set(dungeon.id, smallKeysOf(sram, base, dungeon));
    if (hasBigKey(word, dungeon)) bigKeys.add(dungeon.id);
  }
  return { smallKeys, bigKeys, doneChecks };
};

export { saveProgress };
