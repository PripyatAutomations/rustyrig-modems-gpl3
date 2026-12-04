#!/usr/bin/env python3
"""OZ7IGY PI4 *receive* waveform integration test, independent reference.

The 146 symbols below are transcribed from OZ2M's public OZ7IGY
example, not generated with the C worker's encoder. This synthesizer
feeds FD4 only. It cannot key a transmitter, send FD5 audio or use PTT.
"""
import json
import math
import os
import random
import struct
import subprocess
import sys

WORKER=os.path.abspath(sys.argv[1])
SYMBOLS=(
    "2010033332321212032203220110013130211331"
    "2013213332123121103202001331323230200213"
    "3312300302321020210011020223322223100133"
    "01312130303012202313200211"
)
assert len(SYMBOLS)==146
TONE_HZ=(682.8125,917.1875,1151.5625,1385.9375)

def synth(rate,sequence=SYMBOLS,offset_hz=0,lead=.37,tail=1.2,noise=15):
    randomizer=random.Random(86)
    buf=bytearray(bytes(2*round(rate*lead)))
    frame_samples=0
    phase=0.0
    for symbol in sequence:
        hz=TONE_HZ[int(symbol)]+offset_hz
        inc=2*math.pi*hz/rate
        stop=round((frame_samples/rate + 1/6)*rate)
        count=stop-frame_samples
        # Source symbol clock uses rational 1/6 s, not a rounded 8k block.
        for i in range(count):
            phase+=inc
            if phase>=2*math.pi:phase-=2*math.pi
            amplitude=min(1.,i/(rate*.004),(count-i-1)/(rate*.004))
            sample=int(13800*amplitude*math.sin(phase))
            if noise:sample+=randomizer.randrange(-noise,noise+1)
            buf.extend(struct.pack("<h",max(-32768,min(32767,sample))))
        frame_samples=stop
    # Simulate carrier after the 25-second CW start. It should not
    # produce an additional PI4 decode event.
    count=round(rate*tail)
    for i in range(count):
        phase+=2*math.pi*800/rate
        if phase>=2*math.pi:phase-=2*math.pi
        sample=12000*math.sin(phase)
        buf.extend(struct.pack("<h",int(sample)))
    return bytes(buf)

def decode(pcm,call="OZ7IGY",rate=16000,center=800):
    rd,wr=os.pipe()
    def fd4():
        if rd!=4:os.dup2(rd,4)
        os.set_inheritable(4,True)
    proc=subprocess.Popen([WORKER,call,str(center),str(rate)],
                          stdin=subprocess.DEVNULL,
                          stdout=subprocess.PIPE,stderr=subprocess.PIPE,
                          close_fds=False,preexec_fn=fd4)
    os.close(rd)
    try:
        try:
            for start in range(0,len(pcm),8191):
                os.write(wr,pcm[start:start+8191])
        except BrokenPipeError:
            out,err=proc.communicate(timeout=12)
            raise AssertionError(
                ("PI4 receiver quit before EOF",proc.returncode,err[-1000:],out[-500:])
            )
        os.close(wr);wr=-1
        out,err=proc.communicate(timeout=90)
        assert proc.returncode==0,(proc.returncode,err[-1500:])
        events=[json.loads(x) for x in out.splitlines()]
        assert all(e["type"]=="pi4.decode" and e["mode"]=="PI4" and
                   e["matched_beacon"] is True and e["carrier_hz"]==center and
                   e["total_symbols"]==146 and
                   120<=e["matched_symbols"]<=146 for e in events),events
        return events
    finally:
        if wr>=0:os.close(wr)
        if proc.poll() is None:proc.kill();proc.wait()

for args in ([""],["oz7igy"],["OZ7IGY!"],["OZ7IGY123"],
             ["OZ7IGY","0"],["OZ7IGY","399"],
             ["OZ7IGY","2501"],["OZ7IGY","800","22050"],
             ["OZ7IGY","800","16000","extra"]):
    rc=subprocess.run([WORKER,*args],capture_output=True,timeout=3).returncode
    assert rc==2,(args,rc)

assert not decode(bytes(16000*4),rate=16000)
for rate in (16000,44100,48000):
    events=decode(synth(rate,offset_hz=2.5),rate=rate)
    assert len(events)==1,(rate,events)
    assert events[0]["text"]=="OZ7IGY" and events[0]["call"]=="OZ7IGY"
    assert events[0]["matched_symbols"]>=124,(rate,events)
assert not decode(synth(16000),call="K1ABC",rate=16000)
rng=random.Random(90)
shuffled=list(SYMBOLS);rng.shuffle(shuffled)
assert not decode(synth(16000,sequence="".join(shuffled)),rate=16000)
# Optional full one-minute PI4/CW/carrier fixture is owned by the
# independently installed rustyrig-testdata package.
import importlib.util
import pathlib
import tempfile
import wave
repo=pathlib.Path(__file__).resolve().parents[1]
optional=os.environ.get("RUSTYRIG_TESTDATA_GENERATOR")
paths=([pathlib.Path(optional)] if optional else [])+[
    repo/"rustyrig-testdata/tools/generate-modem-testdata.py",
    repo.parent/"rustyrig-testdata/tools/generate-modem-testdata.py",
    pathlib.Path("/usr/share/rustyrig/testdata/tools/generate-modem-testdata.py")
]
fixture=next((p for p in paths if p.is_file()),None)
if fixture:
    spec=importlib.util.spec_from_file_location("rr_pi4_recording",fixture)
    gen=importlib.util.module_from_spec(spec)
    spec.loader.exec_module(gen)
    with tempfile.TemporaryDirectory() as folder:
        for shift in (250,400):
            path=pathlib.Path(folder)/f"oz7igy-pi4-cw-fsk{shift}-60s.wav"
            gen.oz7igy_pi4_cw(path,fsk_shift=shift)
            with wave.open(str(path),"rb") as wav:
                assert wav.getnchannels()==1 and wav.getframerate()==16000
                assert wav.getnframes()==60*16000
                events=decode(wav.readframes(wav.getnframes()),rate=16000)
            assert len(events)==1,(shift,events)
            assert events[0]["call"]=="OZ7IGY",(shift,events)
    print("PASS: optional 60-second OZ7IGY PI4/CW250/CW400/carrier WAVs")
else:
    print("SKIP: optional OZ7IGY PI4 recordings unavailable")

print("PASS: PI4 known-beacon OZ7IGY 146-symbol 4-FSK RX from native 16/44.1/48k, detune, silence, wrong beacon")
