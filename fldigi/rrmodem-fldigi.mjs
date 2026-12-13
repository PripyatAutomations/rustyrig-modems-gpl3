#!/usr/bin/env -S node --experimental-default-type=module
// SPDX-License-Identifier: GPL-3.0-or-later
// Optional fldigi-web WASM RX adapter, GPLv3: FD4 mono PCM -> FD1 JSONL.
// The original upstream encoder is present in the external runtime but
// deliberately unconnected to FD0, FD5 and the host PTT gate for now.
import fs from 'node:fs';
import path from 'node:path';
import {pathToFileURL} from 'node:url';

const worker = path.basename(process.argv[1] || '');
const family = worker === 'rrmodem-pskr' ? 'pskr' : worker === 'rrmodem-psk8' ? 'psk8' : '';
const modes = {
  pskr: ['PSK125R','PSK250R','PSK500R',
         'PSK63RC4','PSK63RC5','PSK63RC10','PSK63RC20','PSK63RC32',
         'PSK125RC4','PSK125RC5','PSK125RC10','PSK125RC12','PSK125RC16',
         'PSK250RC2','PSK250RC3','PSK250RC5','PSK250RC6','PSK250RC7',
         'PSK500RC2'],
  psk8: ['8PSK125','8PSK125F','8PSK125FL','8PSK250','8PSK250F','8PSK250FL',
           '8PSK500','8PSK500F','8PSK1000','8PSK1000F','8PSK1200F']
};
const chosen = process.argv[2] || (family === 'pskr' ? 'PSK125R':'8PSK125');
const rate = Number(process.argv[3] || '16000');
const center = Number(process.argv[4] || '1500');
if (!family || !modes[family].includes(chosen) ||
    !['16000','44100','48000'].includes(String(rate)) ||
    !Number.isInteger(center) || center<400 || center>3500 ||
    process.argv.length>5) {
  console.error('usage: rrmodem-pskr|rrmodem-psk8 <approved-mode> <rate> <center-hz>');
  process.exit(2);
}
const root=process.env.RR_FLDIGI_WEB_PATH || '/usr/share/rustyrig/fldigi-web';
if (!path.isAbsolute(root)) throw new Error('RR_FLDIGI_WEB_PATH must be absolute');
const coreFile=path.join(root,'web/fldigi-core.js');
const sessionFile=path.join(root,'web/decoder-session.js');
if (!fs.existsSync(coreFile) || !fs.existsSync(sessionFile) ||
    !fs.existsSync(path.join(root,'web/fldigi-core.wasm')))
  throw new Error('Install the optional GPLv3 fldigi-web runtime separately');
const {default:createCore}=await import(pathToFileURL(coreFile).href);
const {createDecoderSession}=await import(pathToFileURL(sessionFile).href);
const core=await createCore();
const available=JSON.parse(core.UTF8ToString(core._web_modes()));
const target=available.find(m=>m.name===chosen && m.enabled);
if (!target) throw new Error('Requested fldigi receive mode absent from installed upstream');
const session=createDecoderSession(core,(event)=>{
  if (event.type!=='decoded' || !event.text) return;
  const message=String(event.text).slice(0,4096);
  if (!message.trim()) return;
  process.stdout.write(JSON.stringify({type:family+'.decode',mode:chosen,text:message})+'\n');
});
session.handle({type:'configure',generation:0,sequence:1,
                settings:{mode:target.id,frequency:center,afc:false,sql:false}});
const buffer=Buffer.alloc(8192);
let carry=Buffer.alloc(0);
try {
  for (;;) {
    let count;
    try {count=fs.readSync(4,buffer,0,buffer.length,null);}
    catch(e){if(e.code==='EINTR')continue;throw e;}
    if (!count) break;
    const samples=Buffer.concat([carry,buffer.subarray(0,count)]);
    const used=samples.length&~1;
    carry=Buffer.from(samples.subarray(used));
    const pcm=new Float32Array(used/2);
    for(let i=0;i<pcm.length;i++) pcm[i]=samples.readInt16LE(i*2)/32768;
    session.handle({type:'audio',generation:0,rate,samples:pcm});
  }
  session.handle({type:'flush',generation:0});
} finally { session.dispose(); }
