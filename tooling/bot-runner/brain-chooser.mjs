/* @layer tooling-scripts @kind logic */
const INDOORS = 0x10000;
const GIVE_UP_AFTER_CHUNKS = 15;
const UNPLANNED_CHUNK_WEIGHT = 5;
const RETRY_AFTER_CHUNKS = 40;
const STEERS_PER_UNPLANNED_CHEST = 2;
const NEW_ROOMS_PATIENCE = 12;
const CHEST_ROOM_PATIENCE = 10;
const EXPLORE_AFTER_GIVING_UP = 10;
const PASSED_OVER = 2;
const SAME_STEP_LIMIT = 4;
const GIVEN_UP_TWICE = 2;
const KNOWN_FIRST_WITHIN = 3;
const KNOWN_FIRST_UP_TO = 8;

const createBackoff = () => {
  const entries = new Map();
  let clock = 0;
  let resumeAt = 0;
  return {
    tick: () => { clock++; },
    ready: () => clock >= resumeAt,
    fails: (id) => entries.get(id)?.fails ?? 0,
    refused: (id) => entries.get(id)?.refused === true,
    skipped: (id) => {
      const entry = entries.get(id);
      return entry !== undefined && clock < entry.at + RETRY_AFTER_CHUNKS * 2 ** (entry.fails - 1);
    },
    fail: (id, refused = false) => {
      entries.set(id, { at: clock, fails: (entries.get(id)?.fails ?? 0) + 1, refused: refused || entries.get(id)?.refused === true });
      resumeAt = clock + EXPLORE_AFTER_GIVING_UP;
    },
  };
};


// The bot reaches the step it was steered to, the next pick steers it to the very same step, and
// so on: it walks off between picks and the step after this one is not walkable. Counted here so
// the check is given up and the step blocked instead of repeating until the run ends.
const sameStepAgain = (me) => {
  const key = me.current?.steering ? `${me.current.id}|${me.current.steering}` : null;
  me.sameStep = key !== null && key === me.lastStep ? me.sameStep + 1 : 1;
  me.lastStep = key;
  return key !== null && me.sameStep >= SAME_STEP_LIMIT;
};

const pick = (ctx, me) => {
  const { brain, mod, call, log, readState, candidates, steer, goToTarget } = ctx;
  const state = readState(brain, mod, call);
  me.options = candidates(brain, state, me.backoff.skipped);
  if (process.env.BOT_BRAIN_DEBUG) log(`[brain] DBG options from ${state.from}: ${me.options.slice(0, 14).map((o) => `${o.check.name}/s${o.sphere}/c${o.cost}`).join(', ')} (of ${me.options.length})`);
  // Candidates the bot itself refused (it stood on the chest's screen and its walk failed until it
  // dropped the goal) or that were given up twice wait behind the rest. A single give-up for
  // lack of time is common and often works on the second go (the Eastern Palace Big Key). Without
  // this a chest already in the bot's map that keeps failing (Blind's Hideout behind its blocks)
  // is taken again each time its pause ends, ahead of every chest that still needs steering
  // toward, and the Eastern Palace never gets a turn on a fresh save.
  const behind = (o) => me.backoff.refused(o.check.id) || me.backoff.fails(o.check.id) >= GIVEN_UP_TWICE;
  const fresh = me.options.filter((o) => !behind(o));
  const tried = me.options.filter(behind);
  me.current = null;
  for (const group of [fresh, tried]) {
    // A chest already in the bot's map goes first only while it is about as near as the nearest
    // candidate and not a long walk; past that the candidates go in order, known or not.
    // Otherwise Link, standing near the Eastern Palace, walks ten screens back to a known chest
    // in Kakariko.
    const first = group[0]?.cost ?? 0;
    const near = group.filter((o) => o.cost <= first || (o.cost <= first + KNOWN_FIRST_WITHIN && o.cost <= KNOWN_FIRST_UP_TO));
    me.current = goToTarget(brain, call, log, near);
    for (const option of group) {
      if (me.current) break;
      me.current = goToTarget(brain, call, log, [option]) ?? steer({ brain, call, log, blocked: me.blocked, all: me.options }, [option]);
    }
    if (me.current) break;
  }
  me.chunks = 0;
  me.newRooms = 0;
  me.roomChunks = 0;
  if (sameStepAgain(me)) {
    log(`[brain] ${me.current.name}: the step through ${me.current.steering} was reached ${SAME_STEP_LIMIT} times running and led no further`);
    giveUp(ctx, me);
    me.current = null;
  }
  if (!me.current && !me.idleSaid) log(`[brain] nothing to go for from ${state.from} (${me.options.length} unopened chests); the bot explores on its own`);
  me.idleSaid = !me.current;
};

const steerUnplanned = (ctx, me) => {
  const { brain, call, log, steer } = ctx;
  const option = me.options.find((o) => o.check.id === me.current.id);
  const steers = me.steeredFor.get(me.current.id) ?? 0;
  if (!option?.answer || steers >= STEERS_PER_UNPLANNED_CHEST) return false;
  call('WasmBotGoToCancel');
  const toward = steer({ brain, call, log, blocked: me.blocked, all: me.options }, [option]);
  if (!toward) return false;
  me.steeredFor.set(me.current.id, steers + 1);
  me.current = toward;
  me.chunks = 0;
  return true;
};

const exploringNewRoom = (ctx, me) => {
  const where = ctx.call('WasmBotWhere');
  if (me.roomsSeen.has(where) || me.newRooms >= NEW_ROOMS_PATIENCE) return false;
  me.roomsSeen.add(where);
  me.newRooms++;
  me.chunks = 0;
  return true;
};

const inChestRoom = (ctx, me) => me.current.gameId?.roomId !== undefined && ctx.call('WasmBotWhere') === (INDOORS | me.current.gameId.roomId);

const giveUp = (ctx, me) => {
  ctx.log(`[brain] giving up on ${me.current.name}`);
  ctx.call('WasmBotGoToCancel');
  if (me.current.steering) me.blocked.add(me.current.steering);
  me.backoff.fail(me.current.id);
  return true;
};

// In the chest's own room the bot may need a while (clear a ring of enemies, lift the pot over the
// switch that reveals the chest, #96): those chunks don't count, up to CHEST_ROOM_PATIENCE of them.
const stillWorking = (ctx, me, status) => {
  if (inChestRoom(ctx, me) && me.roomChunks < CHEST_ROOM_PATIENCE) {
    me.roomChunks++;
    return true;
  }
  // In the dungeon of a chest the bot has no way to yet, it is exploring that dungeon for the
  // way (a key under a pot, then the locked door to the Eastern Palace Big Key room, #139): that
  // counts as work, not as wandering.
  const dungeon = me.options.find((o) => o.check.id === me.current.id)?.check.dungeonId;
  const inItsDungeon = dungeon !== undefined && ctx.dungeonAt(ctx.brain, ctx.readState(ctx.brain, ctx.mod, ctx.call).from) === dungeon;
  // Working on it inside its own dungeon (a fight for the key to its door) gets twice the time.
  me.chunks += status === 1 && inItsDungeon ? 0.5 : status === 1 || inChestRoom(ctx, me) || inItsDungeon ? 1 : UNPLANNED_CHUNK_WEIGHT;
  if (me.chunks < GIVE_UP_AFTER_CHUNKS) return true;
  return status === PASSED_OVER && !me.current.steering && steerUnplanned(ctx, me);
};

const settle = (ctx, me) => {
  const status = ctx.call('WasmBotGoToActive');
  if (status === PASSED_OVER && exploringNewRoom(ctx, me)) return false;
  if (status !== 0) return stillWorking(ctx, me, status) ? false : giveUp(ctx, me);
  if (!me.current.steering && !ctx.readState(ctx.brain, ctx.mod, ctx.call).done.has(me.current.id)) {
    ctx.log(`[brain] the bot dropped ${me.current.name} itself`);
    me.backoff.fail(me.current.id, true);
  }
  return true;
};

const createChooser = (ctx) => {
  const me = { backoff: createBackoff(), blocked: new Set(), steeredFor: new Map(), roomsSeen: new Set(), newRooms: 0, roomChunks: 0, sameStep: 0, lastStep: null, current: null, chunks: 0, idleSaid: false, options: [] };
  const tick = () => {
    me.backoff.tick();
    if (me.current && !settle(ctx, me)) return;
    me.current = null;
    if (me.backoff.ready()) pick(ctx, me);
  };
  return { tick };
};

export { createChooser };
