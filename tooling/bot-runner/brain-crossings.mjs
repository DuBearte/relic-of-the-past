/* @layer tooling-scripts @kind logic */
const NODE_TRANSITION = 3;
const GOTO_ENTRANCE = 0x80;
const GOTO_HOLE = 0x81;
const GAME_ROOM_OW = 0x8000;
const DIR = { U: 1, D: 2, L: 3, R: 4 };

const gridDir = (dx, dy) => {
  if (Math.abs(dx) >= Math.abs(dy) && dx !== 0) return dx > 0 ? DIR.R : DIR.L;
  if (dy !== 0) return dy > 0 ? DIR.D : DIR.U;
  return undefined;
};

const dirBetween = (a, b) => {
  if (a === undefined || b === undefined || ((a ^ b) & GAME_ROOM_OW) !== 0) return undefined;
  const overworld = (a & GAME_ROOM_OW) !== 0;
  const width = overworld ? 8 : 16;
  const rows = overworld ? 8 : Infinity;
  const pa = a & 0x7fff, pb = b & 0x7fff;
  return gridDir((pb % width) - (pa % width), (Math.floor(pb / width) % rows) - (Math.floor(pa / width) % rows));
};

const DIR_NAMES = ['', 'U', 'D', 'L', 'R'];

const CELL_PX = 0x200;
const DARK_WORLD_Y = 0x1000;
const TILE_PX = 8;

const cellOrigin = (cell) => ({ x: (cell & 7) * CELL_PX, y: ((cell >> 3) & 7) * CELL_PX + (cell >= 0x40 ? DARK_WORLD_Y : 0) });

const crossingNear = (brain, from, to, dir) => {
  const runs = brain.crossings.edgeCrossingRuns(from & 0x7f, to & 0x7f);
  const run = runs?.find(([, , requirement]) => requirement === '') ?? runs?.[0];
  if (!run) return -1;
  const mid = Math.floor((run[0] + run[1]) / 2) * TILE_PX + TILE_PX / 2;
  const origin = cellOrigin(from & 0x7f);
  return dir === DIR.U || dir === DIR.D ? origin.x + mid : origin.y + mid;
};

const doorOrHole = ({ entranceId: entrance, holeIndex: hole } = {}) => {
  if (Number.isInteger(entrance)) return { index: entrance, type: GOTO_ENTRANCE, near: -1, label: `entrance ${entrance.toString(16)}` };
  return Number.isInteger(hole) ? { index: hole, type: GOTO_HOLE, near: -1, label: `hole ${hole}` } : undefined;
};

const crossingOf = (brain, step, from, to) => {
  const ownCrossing = from !== undefined && (from & GAME_ROOM_OW) !== 0 ? doorOrHole(step.gameId) : undefined;
  if (ownCrossing) return ownCrossing;
  // Out of an underworld room onto the overworld (a dungeon's or cave's way out): the door known to
  // lead to that area, whatever way it faces; unknown yet, one facing down, as most ways out do.
  if (from !== undefined && to !== undefined && (from & GAME_ROOM_OW) === 0 && (to & GAME_ROOM_OW) !== 0) {
    return { index: DIR.D, type: NODE_TRANSITION, near: -1, toRoom: to, label: `out to ${(to & 0x7f).toString(16)}` };
  }
  const dir = dirBetween(from, to);
  if (dir === undefined) return undefined;
  const near = (from & GAME_ROOM_OW) !== 0 ? crossingNear(brain, from, to, dir) : -1;
  const toRoom = (from & GAME_ROOM_OW) === 0 && (to & GAME_ROOM_OW) === 0 ? to : undefined;
  return { index: dir, type: NODE_TRANSITION, near, toRoom, label: `going ${DIR_NAMES[dir]}${near >= 0 ? ` near ${near.toString(16)}` : ''}` };
};

export { crossingOf };
