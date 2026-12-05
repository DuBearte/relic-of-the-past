/* @layer tests @kind test */
import { describe, expect, it } from 'vitest';
import type { DungeonId } from '@rotp/game-data';
import { saveProgress } from '../../src/save-progress';

const SRAM_BYTES = 0x2000;
const SLOT_WORDS = 0x280;
const CHECKSUM_WORD = 0x4fe;
const VALID_CHECKSUM = 0x5a5a;
const EASTERN: DungeonId = 'dungeon-003';
const DESERT: DungeonId = 'dungeon-004';
const EASTERN_KEYS = 0x37c + 2;
const BIG_KEYS_HIGH = 0x367;
const EASTERN_BIG_KEY_BIT = 0x20;
const LINKS_HOUSE_ROOM_WORD = 0x104 * 2;
const FIRST_CHEST_BIT = 0x10;

const withChecksum = (sram: Uint8Array): Uint8Array => {
  let sum = 0;
  for (let i = 0; i < SLOT_WORDS; i++) if (i * 2 !== CHECKSUM_WORD) sum += (sram[i * 2] ?? 0) | ((sram[i * 2 + 1] ?? 0) << 8);
  const fix = (VALID_CHECKSUM - sum) & 0xffff;
  sram[CHECKSUM_WORD] = fix & 0xff;
  sram[CHECKSUM_WORD + 1] = fix >> 8;
  return sram;
};

describe('saveProgress', { tags: ['critical'] }, () => {
  it('returns null for a save with no valid file', () => {
    expect(saveProgress(new Uint8Array(SRAM_BYTES))).toBeNull();
  });

  it('reads small keys, big keys and done checks per dungeon', () => {
    const empty = saveProgress(withChecksum(new Uint8Array(SRAM_BYTES)));
    const sram = new Uint8Array(SRAM_BYTES);
    sram[EASTERN_KEYS] = 2;
    sram[BIG_KEYS_HIGH] = EASTERN_BIG_KEY_BIT;
    sram[LINKS_HOUSE_ROOM_WORD] = FIRST_CHEST_BIT;
    const progress = saveProgress(withChecksum(sram));
    expect(progress?.smallKeys.get(EASTERN)).toBe(2);
    expect(progress?.smallKeys.get(DESERT)).toBe(0);
    expect(progress?.bigKeys.has(EASTERN)).toBe(true);
    expect(progress?.bigKeys.has(DESERT)).toBe(false);
    expect(progress?.doneChecks.size).toBeGreaterThan(empty?.doneChecks.size ?? 0);
  });
});
