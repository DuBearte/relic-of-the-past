/* @layer tooling-scripts @kind logic */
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
    const value = argv[++i];
    if (value === undefined) throw new Error(`${flag} needs a value`);
    const name = flag.replace(/^--/, '');
    if (LIST_OPTIONS.has(flag)) opts[name] = value.split(',').map((s) => s.trim()).filter(Boolean);
    else if (['--from', '--to', '--keys'].includes(flag)) opts[name] = value;
    else throw new Error(`unknown option ${flag}`);
  }
  if (!opts.from || !opts.to) throw new Error('usage: route.mjs --from SCREEN --to SCREEN [--items a,b] [--checks ...] [--events ...] [--keys all|none] [--json]');
  return opts;
};

const loadModules = async () => {
  const server = await createServer({
    root, configFile: false, logLevel: 'error', appType: 'custom',
    server: { middlewareMode: true, hmr: false, watch: null },
    optimizeDeps: { noDiscovery: true, include: [] },
  });
  const route = await server.ssrLoadModule('/packages/navigation/src/route-query/index.ts');
  const data = await server.ssrLoadModule('/packages/game-data/src/index.ts');
  return { server, route, data };
};

const resolveItem = (data, ref) => {
  const wanted = ref.toLowerCase();
  const item = data.get('item', ref) ?? data.find('item', (i) => i.name.toLowerCase() === wanted)[0];
  if (!item) throw new Error(`no item matches "${ref}"`);
  return item.id;
};

const screenName = (data, id) => `${data.get('screen', id)?.name ?? '?'} (${id})`;

const printAnswer = (data, answer) => {
  const verdict = answer.reachable ? 'reachable' : answer.connected ? 'blocked' : 'not connected';
  console.log(`${screenName(data, answer.from)} -> ${screenName(data, answer.to)}: ${verdict}`);
  for (const step of answer.steps) {
    const blocked = step.missing.length > 0 ? `   needs ${step.missing.join(', ')}` : '';
    console.log(`  ${screenName(data, step.to)} via ${step.connectionId}${blocked}`);
  }
  if (answer.missing.length > 0) console.log(`missing: ${answer.missing.join(', ')}`);
};

const main = async () => {
  const opts = parseArgs(process.argv.slice(2));
  const { server, route, data } = await loadModules();
  try {
    const items = opts.items.map((ref) => resolveItem(data, ref));
    const answer = route.findRoute({ from: opts.from, to: opts.to, items, checks: opts.checks, events: opts.events, keys: opts.keys });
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
