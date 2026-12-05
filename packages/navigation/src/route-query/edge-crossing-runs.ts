/* @layer shared-game @kind logic */
import { EDGE_CROSSINGS } from './edge-crossings.data';
import type { EdgeCrossingRun } from './route-query.type';

let byPair: Map<string, readonly EdgeCrossingRun[]> | undefined;

const pairKey = (a: number, b: number): string => (a < b ? `${a}:${b}` : `${b}:${a}`);

const edgeCrossingRuns = (fromCell: number, toCell: number): readonly EdgeCrossingRun[] | undefined => {
  byPair ??= new Map(EDGE_CROSSINGS.map(([a, b, , runs]) => [pairKey(a, b), runs]));
  return byPair.get(pairKey(fromCell, toCell));
};

export { edgeCrossingRuns };
