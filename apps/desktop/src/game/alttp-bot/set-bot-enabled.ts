/* @layer bridge-wasm @kind logic */
import { getModule } from '@rotp/game-core';
import { log } from '../../log-bus';
import { loadBotMemory } from './load-bot-memory';
import { loadBotRom } from './load-bot-rom';
import { saveBotMemory } from './save-bot-memory';

const enableInCore = (on: boolean): boolean => {
  const mod = getModule();
  return mod ? mod.ccall('WasmBotEnable', 'number', ['number'], [on ? 1 : 0]) !== 0 : false;
};

const setBotEnabled = async (on: boolean): Promise<boolean> => {
  if (!getModule()) {
    log.core('Bot: the game is not running', 'warn');
    return false;
  }
  if (!on) await saveBotMemory();
  let ok = enableInCore(on);
  if (on && !ok && await loadBotRom()) {
    await loadBotMemory();
    ok = enableInCore(on);
  }
  log.core(`Bot: ${on ? 'on' : 'off'}${ok ? '' : ' (refused by the core)'}`, ok ? 'info' : 'warn');
  return ok;
};

export { setBotEnabled };
