/* @layer tooling-scripts @kind logic */
const NODE_CHEST = 2;
const NODE_SPRITE = 5;
const GAME_ROOM_OW = 0x8000;
const UNROUTED_COST = 1000;

const isChest = (c) => c.gameId?.roomId !== undefined && c.gameId?.chestIndex !== undefined;
// The Library book lies on a shelf as a dash item (sprite 0x3b): the bot dashes into it like
// walking up to an NPC (TASK_TALK_NPC). Its record has no sprite type of its own.
const DASH_ITEMS = { 'check-055': 0x3b };
const spriteOf = (c) => c.gameId?.spriteType ?? DASH_ITEMS[c.id];
const isNpc = (c) => (c.kind === 'npc' || DASH_ITEMS[c.id] !== undefined) && spriteOf(c) !== undefined;

// A boss: no node to hand over; the brain steers along the route into the boss room and the bot's
// own boss-room fight takes it from there (#25).
const isBoss = (c) => c.kind === 'boss' && c.gameId?.roomId !== undefined;

const targetChecks = (data) => data.find('check', (c) => c.screenId !== undefined && (isChest(c) || isNpc(c) || isBoss(c)));

const affordable = (check, state) => (check.price ?? 0) <= state.rupees;

const gameRoomOf = (screen) => {
  if (screen?.gameId?.roomIndex !== undefined) return screen.gameId.roomIndex;
  if (screen?.gameId?.overworldIndex !== undefined) return GAME_ROOM_OW | screen.gameId.overworldIndex;
  return undefined;
};

const handOffOf = (brain, check) => {
  if (isBoss(check)) return undefined;
  if (isChest(check)) return { room: check.gameId.roomId, index: check.gameId.chestIndex, type: NODE_CHEST, what: `chest ${check.gameId.chestIndex}` };
  const room = gameRoomOf(brain.data.get('screen', check.screenId));
  return room === undefined ? undefined : { room, index: spriteOf(check), type: NODE_SPRITE, what: `NPC sprite ${spriteOf(check).toString(16)}` };
};

const goToTarget = (brain, call, log, options) => {
  for (const option of options) {
    const { check, cost } = option;
    const hand = handOffOf(brain, check);
    if (!hand || call('WasmBotGoTo', hand.room, hand.index, hand.type) !== 1) continue;
    const away = cost === UNROUTED_COST ? 'on the bot\'s map, no dataset route' : `${cost} screens away`;
    log(`[brain] going to ${check.name} (room ${hand.room.toString(16)} ${hand.what}), ${away}`);
    return check;
  }
  return null;
};

export { UNROUTED_COST, affordable, gameRoomOf, goToTarget, targetChecks };
