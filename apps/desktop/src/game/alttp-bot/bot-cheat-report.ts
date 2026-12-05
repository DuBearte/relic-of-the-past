/* @layer bridge-wasm @kind logic */
import { getModule } from '@rotp/game-core';

const botCheatReport = (): string => {
  const mod = getModule();
  return mod ? String(mod.ccall('WasmBotCheatReport', 'string', [], [])) : '';
};

export { botCheatReport };
