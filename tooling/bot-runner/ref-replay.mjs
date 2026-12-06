/* @layer tooling-scripts @kind logic */
// pnpm bot:ref-replay (#146): replays upstream zelda3's reference playthrough (saves/ref, 13
// chapter snapshots with the joypad log of a whole game) headless, bot and cheats off, and traces
// every room / area change, item and save-flag change. At the end of each chapter the replayed
// state is compared with the chapter's own end snapshot, which tells whether the replay desynced.
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { defaults, loadCore, resolveInputs, stageFiles } from './run-bot.mjs';

const DEVELOPER_TOOLS = 0x40000000;
const CHAPTERS = [
  "Chapter 1 - Zelda's Rescue.sav", 'Chapter 2 - After Eastern Palace.sav', 'Chapter 3 - After Desert Palace.sav',
  'Chapter 4 - After Tower of Hera.sav', 'Chapter 5 - After Hyrule Castle Tower.sav', 'Chapter 6 - After Dark Palace.sav',
  'Chapter 7 - After Swamp Palace.sav', 'Chapter 8 - After Skull Woods.sav', "Chapter 9 - After Gargoyle's Domain.sav",
  'Chapter 10 - After Ice Palace.sav', 'Chapter 11 - After Misery Mire.sav', 'Chapter 12 - After Turtle Rock.sav',
  "Chapter 13 - After Ganon's Tower.sav",
];
const SRAM = 0xf000; // WRAM offset of the save block 0x7EF000
const ROOM_FLAGS = 0x250 * 2; // 0x7EF000..: two bytes per dungeon room (chests, keys, doors, boss)
const OW_FLAGS = [0x280, 0x340]; // overworld area flags (overlays, item pickups)
const ITEMS = [0x340, 0x390]; // inventory, keys, pendants, crystals, progress

const usage = `pnpm bot:ref-replay [--to N] [--dir DIR] [--max-frames N]
Replays chapters 1 to N (default 13) of DIR/<chapter>.sav (default DATA/bot/ref-playthrough) one after
another (each goes on from the previous one's end) and writes DIR/trace-<n>.txt per chapter.`;

const parse = (argv) => {
  const opts = { ...defaults(), profile: 'none', map: 'none', stuck: 'none', chapters: CHAPTERS.map((_, i) => i + 1), maxFrames: 2000000 };
  for (let i = 0; i < argv.length; i++) {
    const f = argv[i];
    if (f === '--help' || f === '-h') { console.log(usage); process.exit(0); }
    const v = argv[++i];
    if (f === '--to') opts.chapters = CHAPTERS.map((_, k) => k + 1).slice(0, Number(v));
    else if (f === '--dir') opts.dir = v;
    else if (f === '--max-frames') opts.maxFrames = Number(v);
    else if (f === '--rom') opts.rom = v;
    else throw new Error(`unknown option ${f}`);
  }
  opts.dir ??= join(opts.data, 'bot', 'ref-playthrough');
  return opts;
};

const hex = (n, w = 2) => n.toString(16).padStart(w, '0');

const where = (w) => {
  const indoors = w[0x1b] !== 0;
  const room = indoors ? w[0xa0] | (w[0xa1] << 8) : w[0x8a];
  return { indoors, room, key: indoors ? `room ${hex(room, 3)}` : `area ${hex(room)}`, x: w[0x22] | (w[0x23] << 8), y: w[0x20] | (w[0x21] << 8) };
};

// How the game moved Link: the main-module / submodule steps seen since he last had control
// (kMainRouting in misc.c, kDungeonSubmodules in dungeon.c, kOverworldSubmodules in overworld.c).
const STAIRS = new Set([0x06, 0x0e, 0x11, 0x12, 0x13]);
const moveKind = (steps) => {
  const has = (m, s) => steps.some(([a, b]) => a === m && (s === undefined || b === s));
  if ([0x05, 0x12, 0x17, 0x1b].some((m) => has(m))) return 'respawn';
  if (has(0x15) || has(0x18)) return 'story-warp'; // Agahnim's and Ganon's warps to the pyramid
  if (has(0x09, 0x23) || has(0x09, 0x2c) || has(0x07, 0x19)) return 'mirror';
  if (has(0x09, 0x2e)) return 'whirlpool';
  if (has(0x0e)) return 'flute';
  if (has(0x11) || has(0x07, 0x07)) return 'hole';
  if (has(0x07, 0x15)) return 'warp-tile';
  if (steps.some(([m, s]) => m === 0x07 && STAIRS.has(s))) return 'stairs';
  if (has(0x06)) return 'entrance';
  if (has(0x0f) || has(0x08)) return 'exit';
  if (has(0x07, 0x02)) return 'door';
  if (steps.some(([m, s]) => m === 0x09 && s > 0 && s < 0x19 || m === 0x0b && s > 0)) return 'edge';
  return `other(${steps.map(([m, s]) => `${hex(m)}.${hex(s)}`).join(' ')})`;
};

// Glitch review (#146 step 4): one-frame position jumps while Link has control. Walking moves at most
// a few pixels a frame; dashing, hookshot and conveyors stay well under JUMP. Jumping down an overworld
// ledge moves Link down in one step, so straight drops outdoors are not counted.
const JUMP = 24;

const refEndWram = (buf) => {
  const h = new Uint32Array(buf.buffer, buf.byteOffset, 8);
  const at = 32 + h[2] + ((h[5] & 1) ? h[6] : 0) + h[6];
  return buf.subarray(at - 4 - 0x20000, at - 4);
};

// One chapter: returns { lines, frames, desync }.
const replayChapter = (mod, call, n, opts) => {
  if (call('WasmDevReplayRef', n) !== 1) return { lines: [`chapter ${n}: the core did not start a replay`], frames: 0, desync: 'no replay' };
  const wramPtr = () => call('WasmProbeWramPtr');
  const snap = () => Uint8Array.from(mod.HEAPU8.subarray(wramPtr(), wramPtr() + 0x20000));
  let prev = snap();
  let here = where(prev);
  const lines = [`0 start ${here.key} at ${hex(here.x, 4)},${hex(here.y, 4)} module ${hex(prev[0x10])}`];
  const moves = [];
  let frame = 0;
  let enteredAt = 0;
  let lastPos = { x: here.x, y: here.y };
  let steps = [];
  let jumps = 0;
  for (; frame < opts.maxFrames && call('WasmDevReplayActive') === 1; frame++) {
    call('WasmDevRunFrame', 0);
    const w = mod.HEAPU8.subarray(wramPtr(), wramPtr() + 0x20000);
    // A load (module 7/9 main state) settles the new room; record changes of the room key only.
    const now = where(w);
    const mod_ = w[0x10]; const sub = w[0x11];
    const control = (mod_ === 0x07 || mod_ === 0x09 || mod_ === 0x0b) && sub === 0;
    if (!control && !steps.some(([m, s]) => m === mod_ && s === sub)) steps.push([mod_, sub]);
    if (now.key !== here.key && (w[0x10] === 0x07 || w[0x10] === 0x09 || w[0x10] === 0x0b)) {
      const kind = moveKind(steps);
      moves.push([here.key, now.key, kind]);
      lines.push(`${frame} move ${here.key} -> ${now.key} ${kind} left at ${hex(lastPos.x, 4)},${hex(lastPos.y, 4)} entered at ${hex(now.x, 4)},${hex(now.y, 4)} (${frame - enteredAt} frames in ${here.key})`);
      here = now;
      enteredAt = frame;
    }
    if (control && now.key === here.key) {
      const jump = Math.max(Math.abs(now.x - lastPos.x), Math.abs(now.y - lastPos.y));
      const ledge = !here.indoors && now.y > lastPos.y && Math.abs(now.x - lastPos.x) <= 2; // jumping down a ledge
      if (steps.length === 0 && jump > JUMP && !ledge) { jumps++; lines.push(`${frame} JUMP in ${here.key}: ${hex(lastPos.x, 4)},${hex(lastPos.y, 4)} -> ${hex(now.x, 4)},${hex(now.y, 4)} (${jump} px in one frame)`); }
      steps = [];
    }
    if (w[0x10] === 0x07 || w[0x10] === 0x09 || w[0x10] === 0x0b) lastPos = { x: now.x, y: now.y };
    const diffs = [];
    for (let a = ITEMS[0]; a < ITEMS[1]; a++) if (w[SRAM + a] !== prev[SRAM + a]) diffs.push(`item ${hex(0xf000 + a, 4)} ${hex(prev[SRAM + a])}->${hex(w[SRAM + a])}`);
    for (let a = 0; a < ROOM_FLAGS; a++) if (w[SRAM + a] !== prev[SRAM + a]) diffs.push(`roomflag ${hex(a >> 1, 3)}${a & 1 ? 'h' : 'l'} ${hex(prev[SRAM + a])}->${hex(w[SRAM + a])}`);
    for (let a = OW_FLAGS[0]; a < OW_FLAGS[1]; a++) if (w[SRAM + a] !== prev[SRAM + a]) diffs.push(`owflag ${hex(a - 0x280)} ${hex(prev[SRAM + a])}->${hex(w[SRAM + a])}`);
    if (diffs.length > 0) lines.push(`${frame} ${here.key} at ${hex(now.x, 4)},${hex(now.y, 4)}: ${diffs.join(', ')}`);
    if (diffs.length > 0 || frame % 64 === 0) prev = Uint8Array.from(w);
    if (w[0x10] === 0x12 && prev[0x10] !== 0x12) lines.push(`${frame} game over in ${here.key}`);
  }
  // Desync test: the replay's end against the chapter file's own end state (its WRAM, the last
  // 0x20000 bytes before 4 junk bytes; the core cannot load upstream's whole snapshot).
  const end = snap();
  const ref = refEndWram(opts.files[n - 1]);
  const sramDiff = [];
  for (let a = 0; a < 0x500; a++) if (end[SRAM + a] !== ref[SRAM + a]) sramDiff.push(hex(0xf000 + a, 4));
  const e = where(end); const r = where(ref);
  const posOk = e.key === r.key && e.x === r.x && e.y === r.y;
  const desync = posOk && sramDiff.length === 0 ? '' : `end ${e.key} ${hex(e.x, 4)},${hex(e.y, 4)} vs snapshot ${r.key} ${hex(r.x, 4)},${hex(r.y, 4)}; ${sramDiff.length} save bytes differ${sramDiff.length ? ` (${sramDiff.slice(0, 8).join(' ')})` : ''}`;
  lines.push(`${frame} end ${desync ? `DESYNC: ${desync}` : 'in sync with the chapter snapshot'}`);
  return { lines, frames: frame, desync, moves, jumps };
};

const SUMMARY = join(dirname(fileURLToPath(import.meta.url)), 'ref-playthrough-moves.txt');

// The committed summary: every distinct room/area change of the playthrough, with the first
// chapter it happens in and how often. Ids only (no ROM data). bot:audit-routes reads it.
const writeSummary = (all) => {
  const seen = new Map();
  for (const { n, moves, desync } of all) {
    for (const [from, to, kind] of moves) {
      const k = `${from} -> ${to}  ${kind}`;
      if (!seen.has(k)) seen.set(k, { n, count: 0, desync });
      seen.get(k).count++;
    }
  }
  const head = ['# Room and overworld-area changes in upstream zelda3\'s reference playthrough (saves/ref, 13 chapters),',
    '# replayed headless by pnpm bot:ref-replay (#146). Each line: from -> to, how (door, stairs, hole, entrance, exit,',
    '# edge, warp-tile, mirror, flute, ...), first chapter, times. Every one was walked.',
    '# "room" ids are dungeon/cave rooms (0x100 and up are caves, shared between places), "area" ids overworld areas.'];
  writeFileSync(SUMMARY, `${[...head, ...[...seen].map(([k, v]) => `${k}  ch${v.n} x${v.count}`)].join('\n')}\n`);
  return seen.size;
};

const main = async () => {
  const opts = parse(process.argv.slice(2));
  const inputs = { ...resolveInputs(opts), sram: undefined, map: undefined, stuck: undefined, state: undefined };
  const { mod, call } = await loadCore({ ...opts, verbose: !!process.env.REF_VERBOSE, quiet: true, out: 'log' }, []);
  stageFiles(mod, inputs);
  mod.FS.mkdirTree('/saves/ref');
  opts.files = CHAPTERS.map((name) => {
    const f = join(opts.dir, name);
    if (!existsSync(f)) throw new Error(`missing ${f} (fetch upstream snesrev/zelda3 saves/ref there)`);
    const buf = readFileSync(f);
    mod.FS.writeFile(`/saves/ref/${name}`, buf);
    return buf;
  });
  call('WasmInitHeadless');
  call('WasmSetGateWord', 0, call('WasmGetGateWord', 0) | DEVELOPER_TOOLS);
  // The gate words reach the game only once it is running (title screen): the replay calls are gated.
  for (let i = 0; i < 300; i++) call('WasmDevRunFrame', 0);
  mkdirSync(opts.dir, { recursive: true });
  const all = [];
  for (const n of opts.chapters) {
    const began = Date.now();
    const r = replayChapter(mod, call, n, opts);
    all.push({ n, ...r });
    writeFileSync(join(opts.dir, `trace-${String(n).padStart(2, '0')}.txt`), `${CHAPTERS[n - 1]}\n${r.lines.join('\n')}\n`);
    const moves = r.lines.filter((l) => / move /.test(l)).length;
    console.log(`ref-replay: chapter ${n}: ${r.frames} frames, ${moves} moves, ${r.jumps} jumps, ${r.desync ? `DESYNC (${r.desync})` : 'in sync'} (${Math.round((Date.now() - began) / 1000)} s)`);
  }
  return all;
};

const run = async () => {
  const all = await main();
  if (all.length === CHAPTERS.length) console.log(`ref-replay: ${writeSummary(all)} distinct moves in ${SUMMARY}`);
};

run().then(() => process.exit(0), (e) => { console.error(`ref-replay: ${e.message}`); process.exit(1); });
