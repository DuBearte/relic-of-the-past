/* @layer bridge-wasm @kind logic */
import { getModule } from '@rotp/game-core';
import { log } from '../../log-bus';
import { BOT_ROM_MEMFS_PATH } from './alttp-bot.constants';
import { pickBotRom } from './pick-bot-rom';

const loadBotRom = async (): Promise<boolean> => {
  const mod = getModule();
  if (!mod) return false;
  const picked = await pickBotRom();
  if (!picked) {
    log.core('Bot: no ROM in the library', 'warn');
    return false;
  }
  const { romFile, bytes } = picked;
  mod.FS.writeFile(BOT_ROM_MEMFS_PATH, bytes);
  const ok = mod.ccall('WasmBotSetRomFile', 'number', ['string'], [BOT_ROM_MEMFS_PATH]) !== 0;
  log.core(`Bot: ROM ${ok ? 'loaded' : 'refused'} (${bytes.length} B from ${romFile})`, ok ? 'info' : 'warn');
  return ok;
};

export { loadBotRom };
