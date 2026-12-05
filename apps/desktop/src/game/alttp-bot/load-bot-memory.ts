/* @layer bridge-wasm @kind logic */
import { getPlatform } from '@drizztdourden08/brock-react';
import { getModule } from '@rotp/game-core';
import { log } from '../../log-bus';
import { BOT_MAP_DISK_PATH, BOT_MAP_END_MARK, BOT_MAP_MEMFS_PATH, BOT_STUCK_DISK_PATH, BOT_STUCK_MEMFS_PATH } from './alttp-bot.constants';

const readSaved = async (path: string): Promise<string | null> => {
  try {
    return await getPlatform().files.readText(path);
  } catch {
    return null;
  }
};

const countLines = (text: string, keep: (line: string) => boolean): number => text.split('\n').filter(keep).length;

const restore = async (diskPath: string, memfsPath: string, what: string): Promise<string | null> => {
  const mod = getModule();
  const text = await readSaved(diskPath);
  if (!mod || text === null) return null;
  if (!text.endsWith(BOT_MAP_END_MARK)) {
    log.core(`Bot: the saved ${what} is incomplete; starting without it`, 'warn');
    return null;
  }
  mod.FS.writeFile(memfsPath, text);
  return text;
};

const loadBotMemory = async (): Promise<void> => {
  const map = await restore(BOT_MAP_DISK_PATH, BOT_MAP_MEMFS_PATH, 'map');
  if (map !== null) log.core(`Bot: map loaded (${countLines(map, (line) => line.startsWith('>'))} screens remembered)`);
  const stuck = await restore(BOT_STUCK_DISK_PATH, BOT_STUCK_MEMFS_PATH, 'stuck report');
  if (stuck !== null) log.core(`Bot: stuck report loaded (${countLines(stuck, (line) => line !== '' && !line.startsWith('#'))} problem spots)`);
};

export { loadBotMemory };
