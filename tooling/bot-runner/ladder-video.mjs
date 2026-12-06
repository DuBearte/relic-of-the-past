/* @layer tooling-scripts @kind logic */
// `pnpm bot:ladder --video`: keeps every Nth frame of the run and encodes it with ffmpeg into an
// mp4 a phone can play, with a caption line (frame, speed, last rung, checks) and the stop reason
// at the end. Frames go straight into ffmpeg; the captions are burned in by a second, short pass.
import { spawn, spawnSync } from 'node:child_process';
import { mkdirSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';

const GAME_FPS = 60;
const VIDEO_FPS = 30;
const SCALE = 3; // 256x224 becomes 768x672
const CAPTION_EVERY = VIDEO_FPS; // one caption per second of video
const END_SECONDS = 6;

const srtTime = (s) => {
  const ms = Math.round(s * 1000);
  const p = (n, w = 2) => String(n).padStart(w, '0');
  return `${p(Math.floor(ms / 3600000))}:${p(Math.floor(ms / 60000) % 60)}:${p(Math.floor(ms / 1000) % 60)},${p(ms % 1000, 3)}`;
};

const defaultVideoPath = (data, from) => {
  const stamp = new Date().toISOString().slice(0, 19).replace(/[:T]/g, '-');
  return join(data, 'bot', 'videos', `ladder-${from ?? 'fresh'}-${stamp}.mp4`);
};

const runFfmpeg = (args) => {
  const r = spawnSync('ffmpeg', ['-hide_banner', '-loglevel', 'error', '-y', ...args], { stdio: ['ignore', 'ignore', 'pipe'] });
  if (r.status !== 0) throw new Error(`ffmpeg failed: ${r.stderr?.toString().trim().split('\n').at(-1)}`);
};

// every: keep one game frame in `every`. Returns { tick(frame, caption), finish(endLine) }.
const startVideo = ({ mod, call, file, every }) => {
  mkdirSync(dirname(file), { recursive: true });
  const raw = `${file}.part.mp4`;
  const subs = `${file}.srt`;
  // A headless core keeps the PPU's build-cap width (wide columns the game never fills, so the
  // picture came out offset with a black bar). Render the classic 256 px screen instead: the sprite
  // band budget is already 0 headless, so this changes the picture only, not the game.
  call('WasmDevSetWideBudget', 0);
  call('WasmDevDumpFrame', 0); // the size is known once a frame was dumped
  const w = call('WasmDevDumpFrameWidth');
  const h = call('WasmDevDumpFrameHeight');
  const ff = spawn('ffmpeg', ['-hide_banner', '-loglevel', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', 'bgra', '-s', `${w}x${h}`,
    '-r', String(VIDEO_FPS), '-i', '-', '-vf', `scale=${w * SCALE}:${h * SCALE}:flags=neighbor`,
    '-c:v', 'libx264', '-preset', 'veryfast', '-crf', '20', '-pix_fmt', 'yuv420p', raw], { stdio: ['pipe', 'ignore', 'pipe'] });
  let err = '';
  ff.stderr.on('data', (d) => { err += d; });
  const closed = new Promise((res) => ff.on('close', res));
  const cues = [];
  let frames = 0;
  const speed = Math.round((every * VIDEO_FPS) / GAME_FPS);

  const tick = (gameFrame, text) => {
    const p = call('WasmDevDumpFrame', 0);
    if (!p) return;
    ff.stdin.write(Buffer.from(mod.HEAPU8.subarray(p, p + w * h * 4)));
    if (frames % CAPTION_EVERY === 0) cues.push({ at: frames / VIDEO_FPS, text: `frame ${gameFrame} · ${speed}x · ${text}` });
    frames++;
  };

  const finish = async (endLine) => {
    ff.stdin.end();
    const code = await closed;
    if (code !== 0) throw new Error(`ffmpeg failed: ${err.trim().split('\n').at(-1)}`);
    const end = frames / VIDEO_FPS;
    const lines = cues.map((c, i) => {
      const to = i + 1 < cues.length ? cues[i + 1].at : end;
      return `${i + 1}\n${srtTime(c.at)} --> ${srtTime(to)}\n${c.text}\n`;
    });
    lines.push(`${cues.length + 1}\n${srtTime(end)} --> ${srtTime(end + END_SECONDS)}\n${endLine}\n`);
    writeFileSync(subs, lines.join('\n'));
    const style = 'FontName=DejaVu Sans,FontSize=11,Outline=1,BorderStyle=3,BackColour=&H80000000,MarginV=6,WrapStyle=0';
    const escaped = subs.replace(/\\/g, '\\\\').replace(/:/g, '\\:').replace(/'/g, "\\'");
    runFfmpeg(['-i', raw, '-vf', `tpad=stop_mode=clone:stop_duration=${END_SECONDS},subtitles='${escaped}':force_style='${style}'`,
      '-c:v', 'libx264', '-preset', 'veryfast', '-crf', '22', '-pix_fmt', 'yuv420p', '-movflags', '+faststart', `${file}.tmp.mp4`]);
    renameSync(`${file}.tmp.mp4`, file);
    rmSync(raw, { force: true });
    rmSync(subs, { force: true });
    return { file, frames, seconds: Math.round(end + END_SECONDS), speed };
  };

  return { tick, finish, every };
};

export { defaultVideoPath, startVideo };
