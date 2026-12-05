/* @layer shared-game @kind logic */
import { connectionTagKeysOf, dungeonForScreen, get, hasTagKey, toScreenIdOrNone } from '@rotp/game-data';
import type { ConnectionRecord, RequirementSet } from '@rotp/game-data';
import { barrierTagsToRequirements } from '../../requirements-map/barrier-tags-to-requirements';
import { resolveKeyWildcards } from '../../requirements-map/resolve-key-wildcards';

const isCrossWorld = (conn: ConnectionRecord): boolean => {
  if (hasTagKey(conn.tags, 'ctx:cross-world') || hasTagKey(conn.tags, 'transit:warp')) return true;
  const fromWorld = get('screen', conn.screenId)?.world;
  const to = toScreenIdOrNone(conn);
  const toWorld = to === undefined ? undefined : get('screen', to)?.world;
  if (fromWorld === undefined || toWorld === undefined) return false;
  return fromWorld !== toWorld;
};

const unresolvedRequirements = (conn: ConnectionRecord): RequirementSet => {
  if (conn.nav?.requirements) return conn.nav.requirements;
  const fromBarriers = barrierTagsToRequirements(connectionTagKeysOf(conn.tags));
  if (fromBarriers.length > 0) return fromBarriers;
  if (isCrossWorld(conn)) return [['moonpearl']];
  return [];
};

const connectionRequirements = (conn: ConnectionRecord): RequirementSet => {
  const reqSet = unresolvedRequirements(conn);
  const dungeon = conn.dungeonId ?? dungeonForScreen(conn.screenId);
  return dungeon === null ? reqSet : resolveKeyWildcards(reqSet, dungeon);
};

export { connectionRequirements };
