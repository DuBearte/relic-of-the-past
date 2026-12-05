/* @layer shared-game @kind logic */
import type { ScreenEdge } from '../simulation/engine/traversal/traversal.type';
import type { ReachContext } from '../simulation/requirements-map/requirements-map.type';
import { missingItems } from './missing-items';
import type { Have, KeyPolicy } from './route-query.type';
import { missingTokens } from './missing-tokens';
import { edgeCrossingMissing } from './edge-crossing-missing';

const keyTokenCovered = (token: string, keys: KeyPolicy): boolean => keys === 'all' && (token.startsWith('smallkey:') || token.startsWith('bigkey:'));

const edgeMissing = (edge: ScreenEdge, ctx: ReachContext, have: Have, keys: KeyPolicy): string[] => {
  const fromTokens = missingTokens(edge.requirements, ctx).filter((token) => !keyTokenCovered(token, keys));
  const req = edge.connection.requirements;
  const fromItems = req ? missingItems(req, have) : [];
  return [...new Set([...fromTokens, ...fromItems, ...edgeCrossingMissing(edge, ctx)])];
};

export { edgeMissing };
