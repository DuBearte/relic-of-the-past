/* @layer tooling-scripts @kind logic */
// pnpm bot:audit-verify: replay the audit's room-to-room findings in the game (#57). For each
// "room A -> room B" the bot is warped into A and asked for the way to B; when it arrives, the link
// exists and the finding is wrong. Arriving proves a link; not arriving proves nothing (the bot may
// lack the item or the way), so those stay findings.
import { spawnSync } from 'node:child_process';
import { join } from 'node:path';
import { defaults, loadCore, resolveInputs, setCheat, stageFiles } from './run-bot.mjs';

const here = import.meta.dirname;
const NODE_TRANSITION = 3;
const SETTLE_FRAMES = 60;
const STEP = 30;
const BUDGET = 3000;
const GRID = 64;

const auditLines = () => {
  const r = spawnSync(process.execPath, [join(here, 'audit-routes.mjs')], { encoding: 'utf8' });
  if (r.status !== 0) throw new Error(`audit-routes failed: ${r.stderr}`);
  const out = [];
  let kind = '';
  for (const line of r.stdout.split('\n')) {
    const head = line.match(/^(\S[\w-]*) \(\d+\)$/);
    if (head) { kind = head[1]; continue; }
    const m = line.match(/^ {2}(connection-\d+) \((\w+)\) room 0x([0-9a-f]+) -> 0x([0-9a-f]+)/);
    if (m && (kind === 'not-in-game' || kind === 'edge-unconfirmed')) out.push({ kind, id: m[1], type: m[2], from: parseInt(m[3], 16), to: parseInt(m[4], 16) });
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

const tryLink = async (opts, inputs, { from, to }) => {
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
  call('WasmProbeWarpToRoom', from, tile[0], tile[1]);
  opts.cheats.forEach((c) => setCheat(call, c));
  call('WasmBotEnable', 1);
  call('WasmBotSetHostPicksChecks', 1);
  call('WasmBotRunFrames', SETTLE_FRAMES);
  let asked = false;
  for (let d = 1; d <= 4 && !asked; d++) asked = call('WasmBotGoToward', from, d, NODE_TRANSITION, -1, to) === 1;
  if (!asked) return 'no way out of the room in the bot map';
  for (let f = 0; f < BUDGET; f += call('WasmBotRunFrames', STEP)) {
    if (call('WasmBotWhere') === (0x10000 | to)) return 'arrived';
    if (call('WasmBotGoToActive') === 0) break;
  }
  return call('WasmBotWhere') === (0x10000 | to) ? 'arrived' : `ended in ${(call('WasmBotWhere') & 0xffff).toString(16)}`;
};

const main = async () => {
  const opts = { ...defaults(), profile: 'none', map: 'none', stuck: 'none', cheats: ['all=on'] };
  const romArg = process.argv.indexOf('--rom');
  if (romArg >= 0) opts.rom = process.argv[romArg + 1];
  opts.state = join(opts.data, 'bot', 'checkpoints', 'hyrule-castle.sav');
  const inputs = { ...resolveInputs(opts), sram: undefined, map: undefined, stuck: undefined };
  const pair = process.argv.indexOf('--pair');
  const findings = pair >= 0 ? process.argv[pair + 1].split(',').map((p) => { const [a, b] = p.split(':').map((x) => parseInt(x, 16)); return { kind: 'pair', id: p, type: 'given', from: a, to: b }; }) : auditLines();
  const only = process.argv.indexOf('--only');
  const list = only >= 0 ? findings.filter((f) => process.argv[only + 1].split(',').includes(f.id)) : findings;
  let disproved = 0;
  for (const f of list) {
    const result = await tryLink(opts, inputs, f);
    if (result === 'arrived') disproved++;
    console.log(`${result === 'arrived' ? 'LINK  ' : 'NOLINK'} ${f.kind.padEnd(16)} ${f.id} (${f.type}) 0x${f.from.toString(16)} -> 0x${f.to.toString(16)}: ${result}`);
  }
  console.log(`audit-verify: ${list.length} findings walked, ${disproved} reached their room (the link exists), ${list.length - disproved} not reached`);
};

main().then(() => process.exit(0), (e) => { console.error(`audit-verify: ${e.stack}`); process.exit(1); });
