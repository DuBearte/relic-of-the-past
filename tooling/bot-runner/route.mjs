/* @layer tooling-scripts @kind logic */
import { readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { createServer } from 'vite';

const root = join(dirname(fileURLToPath(import.meta.url)), '..', '..');
const LIST_OPTIONS = new Set(['--items', '--checks', '--events']);

const parseArgs = (argv) => {
  const opts = { items: [], checks: [], events: [], keys: 'all', json: false };
  for (let i = 0; i < argv.length; i++) {
    const flag = argv[i];
    if (flag === '--json') { opts.json = true; continue; }
    if (flag === '--indoors') { opts.indoors = true; continue; }
    const value = argv[++i];
    if (value === undefined) throw new Error(`${flag} needs a value`);
    const name = flag.replace(/^--/, '');
    if (LIST_OPTIONS.has(flag)) opts[name] = value.split(',').map((s) => s.trim()).filter(Boolean);
    else if (['--from', '--to', '--keys', '--save', '--slot'].includes(flag)) opts[name] = value;
    else throw new Error(`unknown option ${flag}`);
  }
  if (!opts.save && (!opts.from || !opts.to)) throw new Error('usage: route.mjs --from SCREEN --to SCREEN [--items a,b] [--checks ...] [--events ...] [--keys all|none|held] [--save sram.dat [--slot N]] [--indoors] [--json]');
  return opts;
};

const loadModules = async () => {
  const server = await createServer({
    root, configFile: false, logLevel: 'error', appType: 'custom',
    server: { middlewareMode: true, hmr: false, watch: null },
    optimizeDeps: { noDiscovery: true, include: [] },
  });
  const route = await server.ssrLoadModule('/packages/navigation/src/route-query/index.ts');
  const progress = await server.ssrLoadModule('/packages/navigation/src/save-progress/index.ts');
  const data = await server.ssrLoadModule('/packages/game-data/src/index.ts');
  return { server, route, progress, data };
};

const resolveItem = (data, ref) => {
  const wanted = ref.toLowerCase();
  const item = data.get('item', ref) ?? data.find('item', (i) => i.name.toLowerCase() === wanted)[0];
  if (!item) throw new Error(`no item matches "${ref}"`);
  return item.id;
};

const screenName = (data, id) => `${data.get('screen', id)?.name ?? '?'} (${id})`;

const verdictOf = (answer) => {
  if (answer.reachable) return 'reachable';
  return answer.connected ? 'blocked' : 'not connected';
};

const printAnswer = (data, answer) => {
  const verdict = verdictOf(answer);
  console.log(`${screenName(data, answer.from)} -> ${screenName(data, answer.to)}: ${verdict}`);
  for (const step of answer.steps) {
    const blocked = step.missing.length > 0 ? `   needs ${step.missing.join(', ')}` : '';
    console.log(`  ${screenName(data, step.to)} via ${step.connectionId}${blocked}`);
  }
  if (answer.missing.length > 0) console.log(`missing: ${answer.missing.join(', ')}`);
};

const readSave = (progress, opts) => {
  if (!opts.save) return undefined;
  const save = progress.saveProgress(new Uint8Array(readFileSync(opts.save)), Number(opts.slot ?? 0));
  if (!save) throw new Error(`${opts.save} has no valid file in slot ${opts.slot ?? 0}`);
  return save;
};

const printProgress = (data, save) => {
  const keys = [...save.smallKeys].filter(([, n]) => n > 0).map(([d, n]) => `${data.get('dungeon', d)?.name} ${n}`);
  console.log(`small keys: ${keys.join(', ') || 'none'}`);
  console.log(`big keys: ${[...save.bigKeys].map((d) => data.get('dungeon', d)?.name).join(', ') || 'none'}`);
  console.log(`checks done (${save.doneChecks.size}): ${[...save.doneChecks].map((c) => data.get('check', c)?.name ?? c).join(', ')}`);
};

const routeQuery = (opts, items, save) => ({
  from: opts.from, to: opts.to, items, events: opts.events, indoors: opts.indoors === true,
  checks: [...opts.checks, ...(save?.doneChecks ?? [])],
  ...(save && !opts.keysGiven ? { smallKeys: save.smallKeys, bigKeys: save.bigKeys } : { keys: opts.keys }),
});

const main = async () => {
  const opts = parseArgs(process.argv.slice(2));
  opts.keysGiven = process.argv.includes('--keys');
  const { server, route, progress, data } = await loadModules();
  try {
    const save = readSave(progress, opts);
    if (save && (!opts.from || !opts.to)) {
      if (opts.json) console.log(JSON.stringify({ smallKeys: Object.fromEntries(save.smallKeys), bigKeys: [...save.bigKeys], doneChecks: [...save.doneChecks] }, null, 2));
      else printProgress(data, save);
      return;
    }
    const items = opts.items.map((ref) => resolveItem(data, ref));
    const answer = route.findRoute(routeQuery(opts, items, save));
    if (opts.json) console.log(JSON.stringify(answer, null, 2));
    else printAnswer(data, answer);
  } finally {
    await server.close();
  }
};

main().then(() => process.exit(0), (e) => {
  console.error(`route: ${e.message}`);
  process.exit(1);
});
