/* @layer shared-game @kind types */
import type { CheckId, ConnectionId, ItemId, ScreenId } from '@rotp/game-data';
import type { ScreenEdge } from '../simulation/engine/traversal/traversal.type';

type KeyPolicy = 'all' | 'none';

interface RouteQuery {
  from: string;
  to: string;
  items: readonly ItemId[];
  checks?: readonly CheckId[];
  events?: readonly string[];
  keys?: KeyPolicy;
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

export type { Have, KeyPolicy, RouteAnswer, RouteQuery, RouteStep, Visit };
