/* @layer shared-game @kind logic */
import { find, get } from '@rotp/game-data';
import type { ScreenId, ScreenRecord } from '@rotp/game-data';
import { GAME_REF } from './resolve-screen.constants';

const byGameRef = (kind: string, index: number): ScreenRecord | undefined => {
  const key = kind.toLowerCase() === 'ow' ? 'overworldIndex' : 'roomIndex';
  return find('screen', (s) => s.gameId[key] === index)[0];
};

const byName = (name: string): ScreenRecord | undefined => {
  const wanted = name.trim().toLowerCase();
  return find('screen', (s) => s.name.toLowerCase() === wanted)[0];
};

const resolveScreen = (ref: string): ScreenId => {
  const direct = get('screen', ref as ScreenId);
  if (direct) return direct.id;
  const game = GAME_REF.exec(ref);
  const screen = game ? byGameRef(game[1] ?? '', Number(game[2])) : byName(ref);
  if (!screen) throw new Error(`no screen matches "${ref}" (use screen-NNN, ow:<area>, room:<room> or a screen name)`);
  return screen.id;
};

export { resolveScreen };
