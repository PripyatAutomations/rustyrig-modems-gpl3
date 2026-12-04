#!/usr/bin/env python3
"""Hardware-free Contestia RX smoke against Jalocha's native 6-bit mode.

The test-only waveform generator uses the upstream modulator explicitly,
NOT an invented tone sequence. It never opens TX/PTT/FD5.
"""
import json
import os
import subprocess
import sys
import struct
import math
from array import array

WORKER=os.path.abspath(sys.argv[1])
GENERATOR=os.path.abspath(sys.argv[2])

for args in (["3","250"],["8","333"],["8","250","extra"],
             ["abc","250"],["8","5001"],["8","250","22050"],
             ["8","250","48000","extra"]):
    p=subprocess.run([WORKER,*args],capture_output=True,timeout=3)
    assert p.returncode==2,(args,p.returncode)

def native_pcm(data,rate):
    if rate==16000:return data
    src=array("h");src.frombytes(data)
    size=(len(src)*rate)//16000
    dst=array("h")
    for j in range(size):
        idx,part=divmod(j*16000,rate)
        if idx+1>=len(src):break
        dst.append((src[idx]*(rate-part)+src[idx+1]*part)//rate)
    return dst.tobytes()

for tones,bandwidth,rate in ((8,250,16000),(16,500,16000),(32,1000,16000),
                             (8,250,44100),(16,500,48000)):
    generated=subprocess.run([GENERATOR,str(tones),str(bandwidth)],
        capture_output=True,timeout=40,check=True)
    sample=native_pcm(generated.stdout,rate)
    direct_log=generated.stderr.decode(errors="replace")
    assert len(sample)>32000,(tones,bandwidth,len(sample))
    waveform_samples=struct.unpack_from("<"+str(min(len(sample)//2,100000))+"h",sample)
    peak=max(abs(v) for v in waveform_samples)
    rms=math.sqrt(sum(v*v for v in waveform_samples)/len(waveform_samples))
    assert peak>500 and rms>100,(tones,bandwidth,peak,rms)
    rd,wr=os.pipe()
    def fd4():
        if rd!=4:os.dup2(rd,4)
    proc=subprocess.Popen([WORKER,str(tones),str(bandwidth),str(rate)],
        stdin=subprocess.DEVNULL,stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,preexec_fn=fd4,close_fds=False,
        env={**os.environ,"RR_CONTESTIA_DIAG":"1"})
    os.close(rd)
    try:
        for i in range(0,len(sample),4096):os.write(wr,sample[i:i+4096])
        os.close(wr);wr=-1
        stdout,stderr=proc.communicate(timeout=70)
        assert proc.returncode==0,(tones,bandwidth,stderr.decode()[-600:])
        rows=[json.loads(row) for row in stdout.splitlines()]
        assert all(r["type"]=="contestia.decode" and
                   r["tones"]==tones and r["bandwidth_hz"]==bandwidth
                   for r in rows),rows
        msg=" ".join(row["text"] for row in rows)
        assert "CQ" in msg and "TEST" in msg,(
            tones,bandwidth,len(sample),peak,round(rms,1),repr(msg[:400]),direct_log[-300:],stderr.decode()[-900:])
        assert all(abs(row["frequency_offset_hz"])<bandwidth for row in rows),rows
    finally:
        if wr>=0:os.close(wr)
        if proc.poll() is None:proc.kill();proc.wait()

print("PASS: Contestia 8/250 16/500 32/1000, 16/44.1/48k native PCM and RX-only FD4")
