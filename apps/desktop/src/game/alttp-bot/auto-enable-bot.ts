/* @layer bridge-wasm @kind logic */
import { nav } from '@drizztdourden08/brock-react';
import { getModule } from '@rotp/game-core';
import { startupFlag } from '../../launch-flags/startup-flag';
import { BOT_AUTO_POLL_MS, BOT_AUTO_SETTLE_POLLS } from './alttp-bot.constants';
import { setBotEnabled } from './set-bot-enabled';

const autoEnableBot = (): void => {
  if (startupFlag('bot') !== 'on') return;
  let enabledFor: unknown = null;
  let seen: unknown = null;
  let polls = 0;
  window.setInterval(() => {
    const mod = getModule();
    if (mod !== seen) {
      seen = mod;
      polls = 0;
    }
    if (!mod || mod === enabledFor || ++polls < BOT_AUTO_SETTLE_POLLS) return;
    enabledFor = mod;
    void setBotEnabled(true).then((ok) => {
      if (ok) nav.close();
      else enabledFor = null;
    });
  }, BOT_AUTO_POLL_MS);
};

export { autoEnableBot };
