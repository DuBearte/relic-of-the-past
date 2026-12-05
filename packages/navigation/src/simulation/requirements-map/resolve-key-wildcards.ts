/* @layer shared-game @kind logic */
import type { DungeonId, RequirementSet, TraversalRequirement } from '@rotp/game-data';

const resolveToken = (token: TraversalRequirement, dungeon: DungeonId): TraversalRequirement => {
  if (token === 'smallkey:*') return `smallkey:${dungeon}`;
  if (token === 'bigkey:*') return `bigkey:${dungeon}`;
  return token;
};

const resolveKeyWildcards = (reqSet: RequirementSet, dungeon: DungeonId): RequirementSet =>
  reqSet.map((group) => group.map((token) => resolveToken(token, dungeon)));

export { resolveKeyWildcards };
