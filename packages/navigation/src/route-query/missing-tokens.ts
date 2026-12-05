/* @layer shared-game @kind logic */
import type { RequirementSet } from '@rotp/game-data';
import type { ReachContext } from '../simulation/requirements-map/requirements-map.type';
import { requirementsMet } from '../simulation/requirements-map/requirements-met';

const missingTokens = (reqSet: RequirementSet, ctx: ReachContext): string[] => {
  if (requirementsMet(reqSet, ctx)) return [];
  const unmet = reqSet.map((group) => group.filter((token) => !requirementsMet([[token]], ctx)));
  return unmet.reduce((best, cur) => (cur.length < best.length ? cur : best));
};

export { missingTokens };
