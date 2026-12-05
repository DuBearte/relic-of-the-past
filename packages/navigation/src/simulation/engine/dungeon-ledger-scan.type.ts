/* @layer shared-game @kind types */
import type { DungeonId } from '@rotp/game-data';
import type { DungeonLedger } from './dungeon-ledger/dungeon-ledger.type';
import type { EngineState } from './state/state.type';

interface LedgerScan {
  state: EngineState;
  ledger: DungeonLedger;
  dungeon: DungeonId | null;
  handled: Set<string>;
  blockerFor: (key: string) => string | undefined;
}

export type { LedgerScan };
