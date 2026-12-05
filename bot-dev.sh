#!/usr/bin/env bash
# Restart Relic for bot testing: optionally rebuild the WASM core, stop the running dev app,
# then relaunch straight into a profile's game with the bot switched on.
#
#   ./bot-dev.sh            restart (no rebuild)
#   ./bot-dev.sh -b         rebuild the WASM core first (after C changes in core/)
#   ./bot-dev.sh -n         don't turn the bot on automatically
#   ./bot-dev.sh -p NAME    profile to boot (default: rando)
#
# Log: /tmp/relic-bot-dev.log  (bot lines: grep '\[bot\]\|Bot:\|ap_' /tmp/relic-bot-dev.log)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
LOG="${RELIC_LOG:-/tmp/relic-bot-dev.log}"
PROFILE=rando
REBUILD=0
BOT=1
while getopts "bnp:" opt; do
  case "$opt" in
    b) REBUILD=1 ;;
    n) BOT=0 ;;
    p) PROFILE="$OPTARG" ;;
    *) sed -n 2,9p "$0"; exit 1 ;;
  esac
done

export PATH="$HOME/.local/node24/bin:$PATH"

if [ "$REBUILD" = 1 ]; then
  echo "Rebuilding WASM core..."
  # shellcheck disable=SC1091
  source "$HOME/emsdk/emsdk_env.sh" >/dev/null 2>&1
  node "$ROOT/core/wasm-build/build.mjs"
fi

# Stop the running dev app: only processes started from this checkout, never this script's shell.
pids=$(ps -eo pid=,args= | grep -F "$ROOT" | grep -E 'electron|brock|pnpm|vite' \
  | grep -vE 'bot-dev\.sh|grep|zsh -c|bash -c' | awk '{print $1}' || true)
if [ -n "$pids" ]; then
  # Ask the running app to save the bot's map first (DevTools port from the last launch).
  # A crashed game window never answers, so the whole save attempt is capped at 5 seconds.
  timeout 8 node --input-type=module -e '
    setTimeout(() => process.exit(0), 5000);
    try {
      const list = await (await fetch("http://localhost:9333/json", { signal: AbortSignal.timeout(3000) })).json();
      const ws = new WebSocket(list.find((t) => t.type === "page").webSocketDebuggerUrl);
      const expr = "window.__rotpBot?.saveMap?.().then(() => true)";
      await new Promise((done) => {
        ws.onopen = () => ws.send(JSON.stringify({ id: 1, method: "Runtime.evaluate", params: { expression: expr, awaitPromise: true } }));
        ws.onmessage = (m) => { if (JSON.parse(m.data).result?.result?.value === true) console.log("Saved the bot map."); ws.close(); done(); };
        ws.onerror = done;
        setTimeout(done, 5000);
      });
    } catch {}
  ' || true
  echo "Stopping the running app..."
  kill $pids 2>/dev/null || true
  for _ in $(seq 20); do
    alive=$(for p in $pids; do kill -0 "$p" 2>/dev/null && echo "$p"; done || true)
    [ -z "$alive" ] && break
    sleep 0.25
  done
  [ -n "${alive:-}" ] && kill -9 $alive 2>/dev/null || true
fi

flags=(--auto-start "--profile-name=$PROFILE" --visible --sound --remote-debugging-port=9333)
[ "$BOT" = 1 ] && flags+=(--bot=on)

echo "Starting Relic (profile \"$PROFILE\", bot $([ "$BOT" = 1 ] && echo on || echo off)); log: $LOG"
cd "$ROOT/apps/desktop"
ELECTRON_ENABLE_LOGGING=1 nohup pnpm exec brock dev -- -- "${flags[@]}" >"$LOG" 2>&1 &
disown
