/* @layer bridge-wasm @kind logic */
import { getPlatform } from '@drizztdourden08/brock-react';
import { getModule } from '@rotp/game-core';
import { log } from '../../log-bus';
import { botCheatReport } from './bot-cheat-report';
import { BOT_MAP_DISK_PATH, BOT_MAP_END_MARK, BOT_MAP_MEMFS_PATH, BOT_STUCK_DISK_PATH, BOT_STUCK_MEMFS_PATH, BYTES_PER_MB } from './alttp-bot.constants';

const exported = (memfsPath: string): string | null => {
  const mod = getModule();
  if (!mod) return null;
  const text = new TextDecoder().decode(mod.FS.readFile(memfsPath));
  return text.endsWith(BOT_MAP_END_MARK) ? text : null;
};

const keep = async (memfsPath: string, diskPath: string): Promise<void> => {
  const text = exported(memfsPath);
  if (text === null) return;
  try {
    await getPlatform().files.writeText(diskPath, text);
  } catch {
    log.core(`Bot: could not save ${diskPath}`, 'warn');
  }
};

const saveBotMemory = async (): Promise<void> => {
  const mod = getModule();
  if (!mod || mod.ccall('WasmBotExportMemory', 'number', [], []) === 0) return;
  await keep(BOT_MAP_MEMFS_PATH, BOT_MAP_DISK_PATH);
  await keep(BOT_STUCK_MEMFS_PATH, BOT_STUCK_DISK_PATH);
  log.core(`Bot: cheats\n${botCheatReport().trimEnd()}`);
  log.core(`Bot: memory saved (game heap ${Math.round(mod.HEAPU8.length / BYTES_PER_MB)} MB)`);
};

export { saveBotMemory };
