#!/usr/bin/env python3
"""Mock GPLv3 MT63 optional JS PHY; tests FD4, mode validation, no TX."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

worker=Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp)
    module=root/"mt63.mjs"
    module.write_text(
        "export class MT63rx {\n"
        " constructor(bandwidth, longInterleave, integration, squelch) {\n"
        "  if (![500,1000,2000].includes(bandwidth)) throw Error('bandwidth');\n"
        "  this.count=0;\n"
        " }\n"
        " processAudioResample(samples,rate) {\n"
        "  if (![8000,16000,44100,48000].includes(rate)) throw Error('rate');\n"
        "  this.count+=samples.length;\n"
        "  return this.count>=2048 ? 'CQ TEST DE RUSTYRIG' : '';\n"
        " }\n}\n"
        "export class MT63tx { encodeString(text) { return {samples:new Float32Array(16),sampleRate:8000}; } }\n"
    )
    env=dict(os.environ,RR_MT63_MODULE_PATH=str(module))
    for args in (["250S","16000"],["500S","96000"],["1000L","16000","TX"],["blah"]):
        p=subprocess.run(["node",str(worker),*args],capture_output=True,env=env,timeout=4)
        assert p.returncode==2,(args,p.stderr)
    for mode in ("500S","500L","1000S","1000L","2000S","2000L"):
        rd,wr=os.pipe()
        def bind_fd4():
            if rd != 4: os.dup2(rd,4)
        p=subprocess.Popen(["node",str(worker),mode,"16000"],env=env,
                           stdin=subprocess.DEVNULL,stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE,preexec_fn=bind_fd4,close_fds=False)
        os.close(rd)
        try:
            pcm = b"\x80\x01\x04\xfe"*1500
            for i in range(0,len(pcm),1003): os.write(wr,pcm[i:i+1003])
            os.close(wr)
            out,err=p.communicate(timeout=12)
            assert p.returncode==0,(mode,err)
            records=[json.loads(line) for line in out.splitlines()]
            assert records,mode
            assert all(r["type"]=="mt63.decode" and r["mode"]=="MT63"+mode
                       and r["text"]=="CQ TEST DE RUSTYRIG" for r in records),records
        finally:
            if p.poll() is None:p.kill();p.wait()
print("PASS: GPLv3 MT63 500/1000/2000 short/long RX FD4 with TX unarmed")
