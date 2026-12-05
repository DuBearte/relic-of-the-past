/* @layer bridge-wasm @kind logic */
import { assets } from '@rotp/roms';
import { log } from '../../log-bus';
import { platformFiles } from '../../storage/platform-files';
import { listRomsWithStatus } from '../../storage/roms-store';
import { activeRomFile } from '../active-rom-file';
import { BOT_PREFERRED_ROM_SHA1 } from './alttp-bot.constants';
import { romSha1 } from './rom-sha1';

const pickBotRom = async (): Promise<{ romFile: string; bytes: Uint8Array } | null> => {
  const files = platformFiles();
  for (const { romFile } of await listRomsWithStatus()) {
    const bytes = await assets.readRomBytes(files, romFile);
    if (bytes && BOT_PREFERRED_ROM_SHA1.includes(await romSha1(bytes))) return { romFile, bytes };
  }
  const romFile = await activeRomFile();
  const bytes = romFile === null ? null : await assets.readRomBytes(files, romFile);
  if (romFile === null || !bytes) return null;
  log.core(`Bot: no Japan 1.0 ROM in the library, using ${romFile}; ROM tables may not match`, 'warn');
  return { romFile, bytes };
};

export { pickBotRom };
