/* @layer tooling-scripts @kind logic */
import { mkdirSync, readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { homedir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { CHECKPOINTS } from './checkpoints.data.mjs';

const here = dirname(fileURLToPath(import.meta.url));
const WASM_JS = join(here, '..', '..', 'apps', 'desktop', 'public', 'wasm', 'zelda3.js');
const DEVELOPER_TOOLS = 0x40000000;
const NAV_QUERIES = 2048;
const SRAM = 0xf000;
const BOOT_FRAMES = 6000;
const SETTLE_FRAMES = 240;
const BASE_SLOT = 0;
const OUT_SLOT = 1;
const MODULE = { preDungeon: 6, dungeon: 7, overworld: 9 };
const RAM = { linkState: 0x5d, module: 0x10, submodule: 0x11, indoors: 0x1b, room: 0xa0, area: 0x8a, linkY: 0x20, linkX: 0x22, entrance: 0x10e, dungeonId: 0x40c };
const ITEM_BYTES = {
  bow: 0x340, boomerang: 0x341, hookshot: 0x342, bombs: 0x343, powder: 0x344, firerod: 0x345, icerod: 0x346,
  bombos: 0x347, ether: 0x348, quake: 0x349, lamp: 0x34a, hammer: 0x34b, flute: 0x34c, book: 0x34e,
  somaria: 0x350, byrna: 0x351, cape: 0x352, mirror: 0x353, gloves: 0x354, boots: 0x355, flippers: 0x356,
  moonpearl: 0x357, sword: 0x359, shield: 0x35a, armor: 0x35b, pendants: 0x374, arrows: 0x377, crystals: 0x37a,
  magic: 0x37b,
};
const HEALTH_CAP = 0x36c;
const HEALTH = 0x36d;
// The magic meter: full, as after any refill. The save's own value is 0, so the Fire Rod checkpoints
// (ice-palace: Freezors die to fire alone) started with a rod that would not fire (#171).
const MAGIC_POWER = 0x36e;
const MAGIC_FULL = 0x80;
const BIG_KEYS = 0x366;
const RUPEES_SHOWN = 0x360;
const RUPEES = 0x362;
const PROGRESS = 0x3c5;
const PROGRESS_FLAGS = 0x3c6;
const DARK_WORLD = 0x3ca;
// Overworld event byte of area 0x1b (the castle): bit 0x20 is set once the barrier over the door
// to Agahnim's Tower is cut. A checkpoint with the Master Sword has cut it; without the bit the
// barrier stands again outside the tower, and the bot slashes at it instead of walking out.
const CASTLE_EVENTS = 0x29b;
const OVERWORLD_STATE = 0x280;
const BARRIER_CUT = 0x20;
const HEART = 8;
const UNCLE_GONE_AND_ZELDA_SAFE = 0x14;
const SNES = { start: 1 << 3, down: 1 << 5, a: 1 << 8 };
const DOOR_DIR_INSET = [[0, 4], [0, -4], [4, 0], [-4, 0]];

const dataDir = () => join(homedir(), '.config', 'relic-of-the-past', 'Data');

const loadCore = async (data) => {
  const assets = join(data, 'assets', readdirSync(join(data, 'assets')).find((n) => n.endsWith('.dat')));
  const mod = await createRequire(import.meta.url)(WASM_JS)({ noInitialRun: true, print: () => {}, printErr: () => {} });
  mod.FS.writeFile('/zelda3_assets.dat', readFileSync(assets));
  mod.FS.mkdir('/saves');
  const call = (name, ...args) => mod.ccall(name, 'number', args.map((a) => (typeof a === 'string' ? 'string' : 'number')), args);
  call('WasmInitHeadless');
  call('WasmSetGateWord', 0, DEVELOPER_TOOLS);
  call('WasmSetGateWord', 3, call('WasmGetGateWord', 3) | NAV_QUERIES);
  call('WasmDevRunFrame', 0);
  const wram = call('WasmProbeWramPtr');
  const ram = {
    get: (at) => mod.HEAPU8[wram + at],
    get16: (at) => mod.HEAPU8[wram + at] | (mod.HEAPU8[wram + at + 1] << 8),
    set: (at, v) => { mod.HEAPU8[wram + at] = v & 0xff; },
    set16: (at, v) => { mod.HEAPU8[wram + at] = v & 0xff; mod.HEAPU8[wram + at + 1] = (v >> 8) & 0xff; },
  };
  return { mod, call, ram };
};

const frames = (call, n, input = 0) => { for (let i = 0; i < n; i++) call('WasmDevRunFrame', input); };

const NAME_ENTRY = 4;

const nameEntryInput = (phase) => {
  if (phase < 4) return SNES.a;
  return phase >= 16 && phase < 20 ? SNES.start : 0;
};

const bootInput = (module, frame) => {
  const phase = frame % 32;
  if (module === NAME_ENTRY) return nameEntryInput(phase);
  return phase & 8 ? SNES.start : 0;
};

const boot = (core) => {
  const { call, ram } = core;
  for (let i = 0; i < BOOT_FRAMES && ![MODULE.dungeon, MODULE.overworld].includes(ram.get(RAM.module)); i++) {
    call('WasmDevRunFrame', bootInput(ram.get(RAM.module), i));
  }
  if (![MODULE.dungeon, MODULE.overworld].includes(ram.get(RAM.module))) throw new Error('the game did not get past the title screen');
  call('WasmSaveState', BASE_SLOT);
};

const entranceTo = (core, room) => {
  const { mod, call } = core;
  const ptr = call('WasmGetEntranceRooms');
  const count = mod.HEAPU8[ptr] | (mod.HEAPU8[ptr + 1] << 8);
  for (let e = 0; e < count; e++) {
    if ((mod.HEAPU8[ptr + 2 + e * 2] | (mod.HEAPU8[ptr + 3 + e * 2] << 8)) === room) return e;
  }
  throw new Error(`no entrance leads to room ${room.toString(16)}`);
};

const DEFAULT_HEARTS = 3;
const DEFAULT_PROGRESS = 2;
const DARK_WORLD_FLAG = 0x40;

const bigKeyBits = (cp) => (cp.bigkey && cp.palace !== undefined ? 0x8000 >> (cp.palace / 2) : 0);

const giveItems = (ram, cp) => {
  const items = cp.items ?? {};
  const hearts = items.hearts ?? DEFAULT_HEARTS;
  const progress = cp.progress ?? DEFAULT_PROGRESS;
  for (const [name, at] of Object.entries(ITEM_BYTES)) ram.set(SRAM + at, items[name] ?? 0);
  ram.set(SRAM + HEALTH_CAP, hearts * HEART);
  ram.set(SRAM + HEALTH, hearts * HEART);
  ram.set(SRAM + MAGIC_POWER, MAGIC_FULL);
  ram.set(SRAM + PROGRESS, progress);
  ram.set(SRAM + PROGRESS_FLAGS, progress >= DEFAULT_PROGRESS ? UNCLE_GONE_AND_ZELDA_SAFE : 0);
  ram.set(SRAM + DARK_WORLD, cp.darkworld ? DARK_WORLD_FLAG : 0);
  if ((items.sword ?? 0) >= 2) ram.set(SRAM + CASTLE_EVENTS, ram.get(SRAM + CASTLE_EVENTS) | BARRIER_CUT);
  ram.set16(SRAM + BIG_KEYS, bigKeyBits(cp));
  // Entrances already opened on the way here (Kiki's door at the Palace of Darkness): without the
  // flag the brain's logic counts the dungeon Link stands in as shut (#32).
  for (const [area, mask] of cp.opened ?? []) ram.set(SRAM + OVERWORLD_STATE + area, ram.get(SRAM + OVERWORLD_STATE + area) | mask);
  ram.set16(SRAM + RUPEES_SHOWN, items.rupees ?? 0);
  ram.set16(SRAM + RUPEES, items.rupees ?? 0);
  // Room save words (opened chests 0x10 << index, beaten boss 0x800) for a dungeon already done.
  for (const [room, word] of Object.entries(cp.rooms ?? {})) ram.set16(SRAM + Number(room) * 2, word);
};

const enterDungeon = (core, room) => {
  const { call, ram } = core;
  ram.set(RAM.entrance, entranceTo(core, room));
  ram.set(RAM.module, MODULE.preDungeon);
  ram.set(RAM.submodule, 0);
  frames(call, SETTLE_FRAMES);
};

const bossDoor = (core, boss) => {
  const { mod, call } = core;
  const ptr = call('WasmGetRoomDoorInfo', boss);
  const count = mod.HEAPU8[ptr + 1];
  const doors = Array.from({ length: count }, (_, i) => mod.HEAPU8.subarray(ptr + 3 + i * 7, ptr + 10 + i * 7));
  const door = doors.find((d) => d[0] === 1) ?? doors[0];
  if (!door) return { col: 32, row: 48 };
  const [dx, dy] = DOOR_DIR_INSET[door[0]];
  return { col: door[1] + dx, row: door[2] + dy };
};

const enterBossRoom = (core, cp) => {
  const { call, ram } = core;
  enterDungeon(core, cp.room);
  const { col, row } = bossDoor(core, cp.boss);
  call('WasmProbeWarpToRoom', cp.boss, col, row);
  ram.set(RAM.dungeonId, cp.palace);
  call('WasmProbeLoadRoomSprites');
  frames(call, 2);
};

const SNES_DOWN_EXIT_FRAMES = 20;
const LINK_STATE_GROUND = 0;
const EXIT_TRIES = 30;

const walkOut = (core, cp) => {
  const { mod, call, ram } = core;
  const ptr = call('WasmGetRoomDoorInfo', cp.room);
  const doors = Array.from({ length: mod.HEAPU8[ptr + 1] }, (_, i) => mod.HEAPU8.subarray(ptr + 3 + i * 7, ptr + 10 + i * 7));
  const door = doors.find((d) => d[0] === 1);
  if (!door) throw new Error(`room ${cp.room.toString(16)} has no door down to walk out of`);
  call('WasmProbeWarpToRoom', cp.room, door[1], door[2] - 4);
  call('WasmProbeLoadRoomSprites');
  for (let i = 0; i < EXIT_TRIES && !(ram.get(RAM.module) === MODULE.overworld && ram.get(RAM.submodule) === 0 && ram.get(RAM.linkState) === 0); i++) {
    frames(call, SNES_DOWN_EXIT_FRAMES, ram.get(RAM.indoors) ? SNES.down : 0);
  }
};

const place = (core, cp) => {
  if (cp.kind === 'entrance') enterDungeon(core, cp.room);
  else if (cp.kind === 'boss') enterBossRoom(core, cp);
  else if (cp.kind === 'house') walkOut(core, cp);
  if (cp.palace !== undefined) core.ram.set(RAM.dungeonId, cp.palace);
  core.ram.set(RAM.linkState, LINK_STATE_GROUND);
};

const describe = (ram) => {
  const indoors = ram.get(RAM.indoors) !== 0;
  const where = indoors ? `room ${ram.get16(RAM.room).toString(16)}` : `area ${ram.get16(RAM.area).toString(16)}`;
  return `${where}, Link at ${ram.get16(RAM.linkX).toString(16)},${ram.get16(RAM.linkY).toString(16)}, module ${ram.get(RAM.module)}`;
};

const build = (core, cp, outDir) => {
  const { mod, call, ram } = core;
  call('WasmLoadState', BASE_SLOT);
  frames(call, 2);
  giveItems(ram, cp);
  place(core, cp);
  call('WasmSaveState', OUT_SLOT);
  writeFileSync(join(outDir, `${cp.name}.sav`), mod.FS.readFile(`/saves/save${OUT_SLOT}.sav`));
  return describe(ram);
};

const main = async () => {
  const data = process.env.ROTP_DATA ?? dataDir();
  const outDir = join(data, 'bot', 'checkpoints');
  mkdirSync(outDir, { recursive: true });
  const core = await loadCore(data);
  boot(core);
  for (const cp of CHECKPOINTS) console.log(`${cp.name}: ${build(core, cp, outDir)}`);
  console.log(`wrote ${CHECKPOINTS.length} checkpoints to ${outDir}`);
};

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  main().then(() => process.exit(0), (e) => { console.error(`checkpoints: ${e.message}`); process.exit(1); });
}

export { boot };
