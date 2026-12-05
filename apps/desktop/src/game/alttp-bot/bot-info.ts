/* @layer bridge-wasm @kind logic */
import { getModule } from '@rotp/game-core';

const botInfo = (): string => {
  const mod = getModule();
  return mod ? String(mod.ccall('WasmBotGetInfo', 'string', [], [])) : '';
};

export { botInfo };
