#!/usr/bin/env -S node --experimental-default-type=module
// SPDX-License-Identifier: GPL-3.0-or-later
// Optional @hamstudy/mt63 GPLv3 runtime. FD4 PCM16 mono -> FD1 JSON lines.
// No radio/PTT/network access. TX waveforms can be generated offline but
// never sent to FD5 without the shared host authorization gate.
import fs from 'node:fs';
import { pathToFileURL } from 'node:url';

const allowed = new Set(['500S','500L','1000S','1000L','2000S','2000L']);
const mode = process.argv[2] ?? '1000S';
const rateText = process.argv[3] ?? '16000';
if (!allowed.has(mode) || !['8000','16000','44100','48000'].includes(rateText) ||
    process.argv.length > 4) {
  process.stderr.write('usage: rrmodem-mt63 500S|500L|1000S|1000L|2000S|2000L 8000|16000|44100|48000\n');
  process.exit(2);
}
const rate = Number(rateText);
const bandwidth = Number(mode.slice(0, -1));
const longInterleave = mode.endsWith('L');
let path = process.env.RR_MT63_MODULE_PATH || '@hamstudy/mt63';
if (path.startsWith('/')) path = pathToFileURL(path).href;
const { MT63rx, MT63tx } = await import(path);
if (typeof MT63rx !== 'function' || typeof MT63tx !== 'function') {
  throw new Error('Installed GPLv3 MT63 runtime lacks MT63rx/MT63tx');
}
const decoder = new MT63rx(bandwidth, longInterleave, 4, 8.0);

// Offline waveform encoder only, deliberately not exposed on worker FD0.
export function encodeOffline(text) {
  if (typeof text !== 'string' || text.length > 256 || /[\x00-\x08\x0e-\x1f]/.test(text))
    throw new Error('Invalid MT63 TX test text');
  return new MT63tx(bandwidth, longInterleave).encodeString(text);
}
let carry = Buffer.alloc(0);
const buf = Buffer.alloc(8192);
for (;;) {
  let size;
  try { size = fs.readSync(4, buf, 0, buf.length, null); }
  catch (e) { if (e.code === 'EINTR') continue; throw e; }
  if (!size) break;
  const input = Buffer.concat([carry,buf.subarray(0,size)]);
  const used = input.length & ~1;
  carry = Buffer.from(input.subarray(used));
  if (!used) continue;
  const samples = new Float32Array(used/2);
  for (let i=0;i<samples.length;i++) samples[i]=input.readInt16LE(i*2)/32768;
  const decoded = decoder.processAudioResample(samples,rate);
  if (decoded && decoded !== 'ERROR BAD SAMPLE RATE') {
    const text=String(decoded).slice(0,4096);
    process.stdout.write(JSON.stringify({type:'mt63.decode',mode:'MT63'+mode,text})+'\n');
  }
}
