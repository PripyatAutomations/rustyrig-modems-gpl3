#!/usr/bin/env python3
"""Exercise genuine GPLv3 fldigi-web WASM PSKR/8PSK RX via FD4 PCM.
Separate upstream install is provided in RR_FLDIGI_WEB_PATH.
"""
import os
from pathlib import Path
import subprocess
import sys

directory=Path(sys.argv[1]).resolve()
env=dict(os.environ,RR_FLDIGI_WEB_PATH=str(directory))
root=Path.cwd()
for family in ("pskr","8psk"):
    worker=root/("rrmodem-"+family)
    for mode in (("PSK125R","PSK500R") if family=="pskr" else
                 ("8PSK125","8PSK250F")):
        rd,wr=os.pipe()
        def attach_fd4():
            if rd != 4: os.dup2(rd,4)
        p=subprocess.Popen(["node",str(worker),mode,"16000","1500"],
                           env=env,stdin=subprocess.DEVNULL,
                           stdout=subprocess.PIPE,stderr=subprocess.PIPE,
                           preexec_fn=attach_fd4,close_fds=False)
        os.close(rd)
        try:
            pcm=b"\x00\x00"*16000
            for i in range(0,len(pcm),2029):os.write(wr,pcm[i:i+2029])
            os.close(wr);wr=-1
            out,err=p.communicate(timeout=20)
            assert p.returncode==0,(family,mode,err.decode(errors="replace")[-3000:])
            assert not out,(family,mode,out[:300])
        finally:
            if wr>=0:os.close(wr)
            if p.poll() is None:p.kill();p.wait()
    for bad in ("BPSK31","8PSK125;rm","PSK999R"):
        p=subprocess.run(["node",str(worker),bad,"16000","1500"],
                         capture_output=True,env=env,timeout=4)
        assert p.returncode==2,(family,bad,p.stderr)
print("PASS: real fldigi-web GPLv3 PSKR/8PSK modes init and receive 16k FD4 silence, TX unarmed")
