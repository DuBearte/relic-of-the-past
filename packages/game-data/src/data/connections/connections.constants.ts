/* @layer shared-game @kind constants */
import { recordsIn } from '../registry';
import type { ConnectionRecord } from '../types';
import { CORE_PLACEMENTS } from './core-placements.data';

const files = import.meta.glob('../records/connections/**/*.ts', { eager: true });

// Records without a tile placement take the one the game core gives (#57, generated).
const withCorePlacement = (c: ConnectionRecord): ConnectionRecord => {
  const placement = c.placement.tiles.length === 0 ? CORE_PLACEMENTS.get(c.id) : undefined;
  return placement ? { ...c, placement } : c;
};

const ALL_CONNECTIONS: ConnectionRecord[] = recordsIn<ConnectionRecord>(files).map(withCorePlacement);

export { ALL_CONNECTIONS };
