/* @layer tests @kind test */
import { describe, expect, it } from 'vitest';
import { connectionTagKeysOf, find } from '@rotp/game-data';
import type { ConnectionRecord, ConnectionTag, DungeonId, RequirementSet } from '@rotp/game-data';
import { buildAdjacency, createEngineState, requirementsMet } from '../../src';
import { connectionRequirements } from '../../src/simulation/engine/traversal/connection-requirements';
import { buildReachContext } from '../../src/simulation/engine/explorer/build-reach-context';
import { spendKeysForEdge } from '../../src/simulation/engine/hop/spend-keys-for-edge';

const EASTERN: DungeonId = 'dungeon-003';
const DESERT: DungeonId = 'dungeon-004';

const keyBarrier = (kind: string) => (c: ConnectionRecord): boolean => c.canExit && connectionTagKeysOf(c.tags).includes(`barrier:${kind}` as ConnectionTag);
const freshState = (screenId = 'A') => createEngineState({ screenId, tile: { row: 0, col: 0 } }, new Set(), {});

const tokensOf = (conn: ConnectionRecord): string[] => connectionRequirements(conn).flat();
const hasDungeonKey = (tokens: readonly string[]): boolean => tokens.some((t) => t.startsWith('smallkey:dungeon-'));

describe('dungeon keys are per dungeon', { tags: ['critical'] }, () => {
  it('resolves wildcard key barriers to the connection\'s dungeon', () => {
    const keyed = find('connection', keyBarrier('small-key'));
    expect(keyed.length).toBeGreaterThan(0);
    const wild = keyed.filter((c) => tokensOf(c).includes('smallkey:*'));
    const resolved = keyed.filter((c) => hasDungeonKey(tokensOf(c)));
    expect(resolved.length).toBeGreaterThan(wild.length);
  });

  it('spends a key when crossing a small-key door', () => {
    const edge = [...buildAdjacency().values()].flat().find((e) => hasDungeonKey(e.requirements.flat()));
    expect(edge).toBeDefined();
    if (!edge) return;
    const dungeon = edge.requirements.flat().find((t) => t.startsWith('smallkey:'))?.slice('smallkey:'.length) as DungeonId;
    const s = freshState();
    s.keys.set(dungeon, 1);
    spendKeysForEdge(s, edge);
    expect(s.keys.get(dungeon)).toBe(0);
  });

  it('opens a big-key door only with that dungeon\'s big key', () => {
    const s = freshState();
    const need: RequirementSet = [[`bigkey:${EASTERN}`]];
    expect(requirementsMet(need, buildReachContext(s))).toBe(false);
    s.bigKeys.add(DESERT);
    expect(requirementsMet(need, buildReachContext(s))).toBe(false);
    s.bigKeys.add(EASTERN);
    expect(requirementsMet(need, buildReachContext(s))).toBe(true);
  });

});
