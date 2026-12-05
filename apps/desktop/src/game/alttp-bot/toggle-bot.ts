/* @layer bridge-wasm @kind logic */
import { isBotEnabled } from './is-bot-enabled';
import { setBotEnabled } from './set-bot-enabled';

const toggleBot = (): Promise<boolean> => setBotEnabled(!isBotEnabled());

export { toggleBot };
