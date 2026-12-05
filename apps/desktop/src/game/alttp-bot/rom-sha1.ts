/* @layer bridge-wasm @kind logic */
import { ROM_BANK_BYTES, SMC_HEADER_BYTES } from './alttp-bot.constants';

const romSha1 = async (bytes: Uint8Array): Promise<string> => {
  const body = bytes.length % ROM_BANK_BYTES === SMC_HEADER_BYTES ? bytes.subarray(SMC_HEADER_BYTES) : bytes;
  const digest = await crypto.subtle.digest('SHA-1', new Uint8Array(body));
  return Array.from(new Uint8Array(digest), (b) => b.toString(16).padStart(2, '0')).join('').toUpperCase();
};

export { romSha1 };
