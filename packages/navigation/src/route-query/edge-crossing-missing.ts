/* @layer shared-game @kind logic */
import { get } from '@rotp/game-data';
import type { ScreenEdge } from '../simulation/engine/traversal/traversal.type';
import type { ReachContext } from '../simulation/requirements-map/requirements-map.type';
import { requirementsMet } from '../simulation/requirements-map/requirements-met';
import { edgeCrossingRuns } from './edge-crossing-runs';
import { NO_CROSSING } from './find-route.constants';

const cellOf = (screenId: string): number | undefined => get('screen', screenId as never)?.gameId.overworldIndex;

const runMissing = (requirement: string, ctx: ReachContext): string[] =>
  requirement.split('+').filter((token) => token !== '' && !requirementsMet([[token as never]], ctx));

const edgeCrossingMissing = (edge: ScreenEdge, ctx: ReachContext): string[] => {
  if (edge.connection.kind !== 'edge') return [];
  const from = cellOf(edge.connection.screenId);
  const to = cellOf(edge.to);
  if (from === undefined || to === undefined) return [];
  const runs = edgeCrossingRuns(from, to);
  if (runs === undefined) return [];
  if (runs.length === 0) return [NO_CROSSING];
  const options = runs.map(([, , requirement]) => runMissing(requirement, ctx));
  return options.reduce((best, cur) => (cur.length < best.length ? cur : best));
};

export { edgeCrossingMissing };
