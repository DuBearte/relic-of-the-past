/* @layer tests @kind test */
import { it, expect } from 'vitest';
import type { SimChest } from '@rotp/navigation';
import { discoverTargets, emptySnapshot } from '@rotp/navigation';
import { describeDataset } from '../../dataset-guard';
import { CHEST_ROOM } from './discover.constants';
import { baseObs } from './base-obs';
import { freshState } from './fresh-state';

const EASTERN = 'dungeon-003';

const bigChest: SimChest = { roomId: CHEST_ROOM, chestIndex: 0, isBig: true, tile: { row: 0, col: 0 }, posKnown: true, opened: false, itemId: 0x12 };

const reachedBelow = (): boolean[][] => [[false], [false], [true]];

describeDataset('discoverTargets and big chests', { tags: ['critical'] }, () => {
  it('skips a big chest until a big key is held', () => {
    const state = freshState();
    const obs = baseObs(emptySnapshot());
    obs.interactables = { chests: [bigChest], sprites: [], doors: [] };
    expect(discoverTargets(state, obs, reachedBelow())).toHaveLength(0);
    state.bigKeys.add(EASTERN);
    expect(discoverTargets(state, obs, reachedBelow())).toHaveLength(1);
  });
});
