/* @layer tooling-scripts @kind logic */
// pnpm bot:audit-verify: replay the audit's room-to-room findings in the game (#57). For each
// "room A -> room B" the bot is warped into A and asked for the way to B; when it arrives, the link
// exists and the finding is wrong. Arriving proves a link; not arriving proves nothing (the bot may
// lack the item or the way), so those stay findings.
import { spawnSync } from 'node:child_process';
import { appendFileSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { CHECKPOINTS } from './checkpoints.data.mjs';
import { createServer } from 'vite';
import { defaults, loadCore, resolveInputs, setCheat, stageFiles } from './run-bot.mjs';

const here = import.meta.dirname;
const NODE_TRANSITION = 3;
const SETTLE_FRAMES = 60;
const EXPLORE_FRAMES = 1200;
const CHILD_SECONDS = 120;
const STEP = 30;
const BUDGET = 3000;
const GRID = 64;
const DUNGEON_ID = 0x040c;
const root = join(here, '..', '..');

const auditLines = () => {
  const r = spawnSync(process.execPath, [join(here, 'audit-routes.mjs')], { encoding: 'utf8' });
  if (r.status !== 0) throw new Error(`audit-routes failed: ${r.stderr}`);
  const out = [];
  let kind = '';
  for (const line of r.stdout.split('\n')) {
    const head = line.match(/^(\S[\w-]*) \(\d+\)$/);
    if (head) { kind = head[1]; continue; }
    const m = line.match(/^ {2}(connection-\d+) \((\w+)\) room 0x([0-9a-f]+) -> 0x([0-9a-f]+)/);
    if (m && (kind === 'not-in-game' || kind === 'needs-walking-verifier' || kind === 'edge-unconfirmed')) out.push({ kind, id: m[1], type: m[2], from: parseInt(m[3], 16), to: parseInt(m[4], 16) });
  }
  return out;
};

// A floor tile near the middle of the room's upper layer, with floor all round it.
const startTile = (mod, call, room) => {
  const p = call('WasmBuildRoomAttrGrid', room);
  const g = mod.HEAPU8.slice(p, p + GRID * GRID);
  const floor = (x, y) => x > 0 && y > 0 && x < GRID - 1 && y < GRID - 1 && g[y * GRID + x] === 0;
  const cells = [];
  for (let y = 2; y < GRID - 2; y++) for (let x = 2; x < GRID - 2; x++) {
    if ([-1, 0, 1].every((dy) => [-1, 0, 1].every((dx) => floor(x + dx, y + dy)))) cells.push([x, y]);
  }
  cells.sort((a, b) => Math.hypot(a[0] - 32, a[1] - 32) - Math.hypot(b[0] - 32, b[1] - 32));
  return cells[0];
};

const tryLink = async (opts, inputs, { from, to, palace }) => {
  const { mod, call } = await loadCore({ ...opts, quiet: true }, []);
  stageFiles(mod, inputs);
  call('WasmInitHeadless');
  call('WasmLoadSram');
  call('WasmBotSetRomFile', '/alttp_bot_rom.sfc');
  if (inputs.state) call('WasmBotLoadState', '/bot_start.sav');
  call('WasmSetGateWord', 0, call('WasmGetGateWord', 0) | 0x40000000);
  call('WasmSetGateWord', 3, call('WasmGetGateWord', 3) | 2048);
  const tile = startTile(mod, call, from);
  if (!tile) return 'no floor to start on';
  // The room's own dungeon, or the bot's map takes it for the checkpoint's dungeon and asserts (#125).
  if (palace !== undefined) mod.HEAPU8[call('WasmProbeWramPtr') + DUNGEON_ID] = palace;
  call('WasmProbeWarpToRoom', from, tile[0], tile[1]);
  opts.cheats.forEach((c) => setCheat(call, c));
  call('WasmBotEnable', 1);
  // Let the bot map the room and its neighbours on its own first; from a cold map it rarely knows
  // a way toward the target yet.
  call('WasmBotRunFrames', EXPLORE_FRAMES);
  if (call('WasmBotWhere') !== (0x10000 | from)) {
    if (call('WasmBotWhere') === (0x10000 | to)) return 'arrived';
    call('WasmProbeWarpToRoom', from, tile[0], tile[1]);
  }
  call('WasmBotSetHostPicksChecks', 1);
  call('WasmBotRunFrames', SETTLE_FRAMES);
  // The bot maps the room (and the rooms beside it) over its first frames; ask again until it can.
  let asked = false;
  for (let t = 0; t < 20 && !asked; t++) {
    for (let d = 1; d <= 4 && !asked; d++) asked = call('WasmBotGoToward', from, d, NODE_TRANSITION, -1, to) === 1;
    if (!asked) call('WasmBotRunFrames', SETTLE_FRAMES);
  }
  if (!asked) return 'no way out of the room in the bot map';
  for (let f = 0; f < BUDGET; f += call('WasmBotRunFrames', STEP)) {
    if (call('WasmBotWhere') === (0x10000 | to)) return 'arrived';
    if (call('WasmBotGoToActive') === 0) break;
  }
  return call('WasmBotWhere') === (0x10000 | to) ? 'arrived' : `ended in ${(call('WasmBotWhere') & 0xffff).toString(16)}`;
};

// The checkpoint to start a finding from: the one inside its room's dungeon, else Hyrule Castle.
const checkpointFor = (palace) => CHECKPOINTS.find((c) => c.kind === 'entrance' && c.palace === palace)?.name ?? 'hyrule-castle';

const main = async () => {
  const opts = { ...defaults(), profile: 'none', map: 'none', stuck: 'none', cheats: ['all=on'] };
  const romArg = process.argv.indexOf('--rom');
  if (romArg >= 0) opts.rom = process.argv[romArg + 1];
  const childArg = process.argv.indexOf('--child');
  if (childArg >= 0) {
    const f = JSON.parse(process.argv[childArg + 1]);
    opts.state = join(opts.data, 'bot', 'checkpoints', `${checkpointFor(f.palace)}.sav`);
    const inputs = { ...resolveInputs(opts), sram: undefined, map: undefined, stuck: undefined };
    console.log(`RESULT ${await tryLink(opts, inputs, f)}`);
    return;
  }
  const pair = process.argv.indexOf('--pair');
  const findings = pair >= 0 ? process.argv[pair + 1].split(',').map((p) => { const [a, b] = p.split(':').map((x) => parseInt(x, 16)); return { kind: 'pair', id: p, type: 'given', from: a, to: b }; }) : auditLines();
  const only = process.argv.indexOf('--only');
  // Each finding's dungeon (its connection's), for the warp.
  const server = await createServer({ root, configFile: false, logLevel: 'error', appType: 'custom', server: { middlewareMode: true, hmr: false, watch: null }, optimizeDeps: { noDiscovery: true, include: [] } });
  const data = await server.ssrLoadModule('/packages/game-data/src/index.ts');
  const palaceOfRoom = new Map();
  for (const c of data.find('connection', (x) => x.dungeonId !== undefined)) {
    const room = data.get('screen', c.screenId)?.gameId?.roomIndex;
    const palace = data.get('dungeon', c.dungeonId)?.gameId?.palaceIndex;
    if (room !== undefined && palace !== undefined) palaceOfRoom.set(room, palace);
  }
  await server.close();
  for (const f of findings) f.palace = palaceOfRoom.get(f.from);
  const list = only >= 0 ? findings.filter((f) => process.argv[only + 1].split(',').includes(f.id)) : findings;
  let disproved = 0;
  const arrived = [];
  for (const f of list) {
    // Each finding in its own process with a time limit: a bot that hangs costs one finding.
    const child = spawnSync(process.execPath, [import.meta.filename, '--child', JSON.stringify(f), ...(romArg >= 0 ? ['--rom', opts.rom] : [])], { encoding: 'utf8', timeout: CHILD_SECONDS * 1000, maxBuffer: 64 * 1024 * 1024 });
    const line = (child.stdout ?? '').split('\n').find((l) => l.startsWith('RESULT '));
    const result = line ? line.slice(7) : child.error?.code === 'ETIMEDOUT' || child.signal ? `timed out after ${CHILD_SECONDS} s` : `bot stopped: ${(child.stderr ?? '').split('\n').find((l) => /Assertion|Error/.test(l))?.slice(0, 120) ?? `exit ${child.status}`}`;
    if (result === 'arrived') { disproved++; arrived.push(f); }
    console.log(`${result === 'arrived' ? 'LINK  ' : 'NOLINK'} ${f.kind.padEnd(16)} ${f.id} (${f.type}) 0x${f.from.toString(16)} -> 0x${f.to.toString(16)}: ${result}`);
  }
  if (process.argv.includes('--record')) {
    const file = join(here, 'audit-proven.txt');
    const have = new Set(readFileSync(file, 'utf8').split('\n').map((l) => l.split(/\s+/)[0]));
    const add = arrived.filter((f) => f.kind !== 'pair' && !have.has(f.id)).map((f) => `${f.id} (${f.type}) 0x${f.from.toString(16)} -> 0x${f.to.toString(16)}`);
    if (add.length > 0) appendFileSync(file, `${add.join('\n')}\n`);
    console.log(`recorded ${add.length} proven links in ${file}`);
  }
  console.log(`audit-verify: ${list.length} findings walked, ${disproved} reached their room (the link exists), ${list.length - disproved} not reached`);
};

main().then(() => process.exit(0), (e) => { console.error(`audit-verify: ${e.stack}`); process.exit(1); });
