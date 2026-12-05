/* @layer bridge-wasm @kind logic */
import { getModule } from '@rotp/game-core';

const isBotEnabled = (): boolean => {
  const mod = getModule();
  return mod ? mod.ccall('WasmBotIsEnabled', 'number', [], []) !== 0 : false;
};

export { isBotEnabled };
