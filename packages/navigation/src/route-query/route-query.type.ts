/* @layer shared-game @kind types */
import type { CheckId, ConnectionId, DungeonId, ItemId, ScreenId } from '@rotp/game-data';
import type { ScreenEdge } from '../simulation/engine/traversal/traversal.type';

type KeyPolicy = 'all' | 'none' | 'held';

interface RouteQuery {
  from: string;
  to: string;
  items: readonly ItemId[];
  checks?: readonly CheckId[];
  events?: readonly string[];
  keys?: KeyPolicy;
  smallKeys?: ReadonlyMap<DungeonId, number>;
  bigKeys?: ReadonlySet<DungeonId>;
  /** Stay under a roof: a step onto an overworld screen counts as blocked (Zelda leaves Link outdoors). */
  indoors?: boolean;
  /** Connections the caller knows are shut right now (a story gate the records do not carry). */
  closed?: readonly ConnectionId[];
}

interface RouteStep {
  from: ScreenId;
  to: ScreenId;
  connectionId: ConnectionId;
  missing: readonly string[];
}

interface RouteAnswer {
  from: ScreenId;
  to: ScreenId;
  reachable: boolean;
  connected: boolean;
  steps: readonly RouteStep[];
  missing: readonly string[];
}

interface Have {
  items: ReadonlySet<ItemId>;
  checks: ReadonlySet<CheckId>;
}

interface Visit {
  cost: number;
  via?: { screen: ScreenId; edge: ScreenEdge; missing: string[] };
}

type EdgeCrossingRun = readonly [number, number, string];

type EdgeCrossingRow = readonly [number, number, 'east' | 'south', readonly EdgeCrossingRun[]];

export type { EdgeCrossingRow, EdgeCrossingRun, Have, KeyPolicy, RouteAnswer, RouteQuery, RouteStep, Visit };
