/* @layer bridge-wasm @kind logic */
import { autoEnableBot } from './auto-enable-bot';
import { botCheatReport } from './bot-cheat-report';
import { botInfo } from './bot-info';
import { BOT_MAP_SAVE_MS } from './alttp-bot.constants';
import { isBotEnabled } from './is-bot-enabled';
import { saveBotMemory } from './save-bot-memory';
import { setBotCheat } from './set-bot-cheat';
import { setBotEnabled } from './set-bot-enabled';
import { toggleBot } from './toggle-bot';

const isToggleKey = (e: KeyboardEvent): boolean => e.ctrlKey && e.shiftKey && !e.altKey && e.code === 'KeyB';

const installBotHotkey = (): void => {
  window.addEventListener('keydown', (e) => {
    if (!isToggleKey(e) || e.repeat) return;
    e.preventDefault();
    void toggleBot();
  }, { capture: true });
  autoEnableBot();
  window.setInterval(() => {
    if (isBotEnabled()) void saveBotMemory();
  }, BOT_MAP_SAVE_MS);
  Object.assign(window, { __rotpBot: { toggle: toggleBot, enable: setBotEnabled, enabled: isBotEnabled, info: botInfo, saveMap: saveBotMemory, cheats: botCheatReport, setCheat: setBotCheat } });
};

export { installBotHotkey };
