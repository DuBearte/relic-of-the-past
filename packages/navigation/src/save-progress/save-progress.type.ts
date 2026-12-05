/* @layer shared-game @kind types */
import type { CheckId, DungeonId } from '@rotp/game-data';

interface SaveProgress {
  smallKeys: ReadonlyMap<DungeonId, number>;
  bigKeys: ReadonlySet<DungeonId>;
  doneChecks: ReadonlySet<CheckId>;
}

export type { SaveProgress };
