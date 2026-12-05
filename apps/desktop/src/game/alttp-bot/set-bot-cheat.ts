/* @layer bridge-wasm @kind logic */
import { getModule } from '@rotp/game-core';

const setBotCheat = (name: string, on: boolean): boolean => {
  const mod = getModule();
  return mod ? mod.ccall('WasmBotSetCheat', 'number', ['string', 'number'], [name, on ? 1 : 0]) !== 0 : false;
};

export { setBotCheat };
