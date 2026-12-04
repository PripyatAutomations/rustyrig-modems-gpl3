#!/usr/bin/env python3
"""Independent phase-keyed 33-tone IFKP/FSQ waveform receiver tests.

This module synthesizes sound solely for offline FD4 tests; it has no TX
device, FD5, PTT, rig interface, or transmit permission.
"""
import json,math,os,random,struct,subprocess,sys
import importlib.util,pathlib,tempfile,wave
IFKP=os.path.abspath(sys.argv[1])
FSQ=os.path.abspath(sys.argv[2])
TEXT="CQ TEST 599 DE K1ABC"

# Independently specified IFKP.V1 and FSQ single/two-symbol mappings.
# The decoder uses the original fldigi table; these fixture codes do not.
UC={chr(ord('A')+i):(i+1,29) for i in range(26)}
NUM={str(i):((i or 10),30) for i in range(10)}
def keys(fsq):
    return {**UC,**NUM," ":(0,) if fsq else (28,)}

def make_pcm(text,mode,rate,reverse=False):
    fsq=mode.startswith("FSQ")
    base=12000 if fsq else 16000
    spacing=base*3/4096
    rates={"FSQ15":12000/8192,"FSQ2":12000/6144,
           "FSQ3":12000/4096,"FSQ45":12000/3072,"FSQ6":12000/2048,
           "IFKP05":16000/8192,"IFKP1":16000/4096,"IFKP2":16000/2048}
    baud=rates[mode]
    nibbles=[0]*7
    for ch in text:
        nibbles.extend(keys(fsq)[ch])
    nibbles.extend([0]*3)
    tone=0
    rng=random.Random(172)
    data=bytearray(b"\0"*(2*round(rate*.25)))
    clock=round(rate*.25)
    for nibble in nibbles:
        tone=(tone+1+nibble)%33
        current=32-tone if reverse else tone
        hz=1500+(current-16)*spacing
        symbols=round(rate/baud)
        for j in range(symbols):
            # Rounded independent symbol clock, no receiver state imported.
            phase=(clock+j)*hz/rate
            audio=12500*math.sin(2*math.pi*phase)+rng.gauss(0,18)
            value=max(-32768,min(32767,round(audio)))
            data.extend(struct.pack("<h",value))
        clock+=symbols
    data.extend(b"\0"*(2*round(rate*2.2)))
    return bytes(data)

def run(worker,mode,rate,pcm):
    reading,writing=os.pipe()
    def fd4():
        if reading!=4:os.dup2(reading,4)
        os.set_inheritable(4,True)
    process=subprocess.Popen([worker,mode,"1500",str(rate)],
        stdin=subprocess.DEVNULL,stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,close_fds=False,preexec_fn=fd4)
    os.close(reading)
    try:
        for i in range(0,len(pcm),8191):
            try:
                os.write(writing,pcm[i:i+8191])
            except BrokenPipeError as error:
                out,err=process.communicate(timeout=8)
                raise AssertionError(
                    (mode,rate,"worker exited during PCM feed",
                     process.returncode,err[-1000:],out[-300:],i,len(pcm))
                ) from error
        os.close(writing);writing=-1
        output,errors=process.communicate(timeout=100)
        assert process.returncode==0,(mode,rate,errors[-500:])
        events=[json.loads(row) for row in output.splitlines()]
        assert all(x["type"]==("fsq.decode" if worker==FSQ else "ifkp.decode")
                   and x["mode"]==mode and x["center_hz"]==1500
                   for x in events),events
        return "".join(x["text"] for x in events)
    finally:
        if writing>=0:os.close(writing)
        if process.poll() is None:process.kill();process.wait()

for worker,modes in ((IFKP,["IFKP05","IFKP1","IFKP2"]),
                     (FSQ,["FSQ15","FSQ2","FSQ3","FSQ45","FSQ6"])):
    for args in (["BAD"],["IFKP4"],["FSQ9"],["IFKP1","0"],
                 ["FSQ3","5001"],["FSQ3","1500","22050"],
                 ["FSQ3","1500","48000","extra"]):
        proc=subprocess.run([worker,*args],capture_output=True,timeout=3)
        assert proc.returncode==2,(worker,args,proc.returncode)
    for index,mode in enumerate(modes):
        rate=(16000,44100,48000)[index%3]
        decoded=run(worker,mode,rate,make_pcm(TEXT,mode,rate))
        assert TEXT in decoded,(mode,rate,repr(decoded))
    assert not run(worker,modes[0],16000,bytes(32000))

# Optional independent recordings live in rustyrig-testdata, not this
# package or the GPLv2 application. CI checks out that source explicitly.
repo=pathlib.Path(__file__).resolve().parents[1]
optional=os.environ.get("RUSTYRIG_TESTDATA_GENERATOR")
paths=([pathlib.Path(optional)] if optional else [])+[
    repo/"rustyrig-testdata/tools/generate-modem-testdata.py",
    repo.parent/"rustyrig-testdata/tools/generate-modem-testdata.py",
    pathlib.Path("/usr/share/rustyrig/testdata/tools/generate-modem-testdata.py")
]
fixture=next((p for p in paths if p.is_file()),None)
if fixture:
    spec=importlib.util.spec_from_file_location("rr_ifkplus_recording",fixture)
    gen=importlib.util.module_from_spec(spec)
    spec.loader.exec_module(gen)
    with tempfile.TemporaryDirectory() as folder:
        for worker,mode,fn in ((IFKP,"IFKP1","ifkp1-cq-test-599.wav"),
                               (FSQ,"FSQ3","fsq3-cq-test-599.wav")):
            path=pathlib.Path(folder)/fn
            gen.ifkp_fsq(path,fsq=worker==FSQ)
            with wave.open(str(path),"rb") as wav:
                assert wav.getnchannels()==1 and wav.getframerate()==16000
                result=run(worker,mode,16000,wav.readframes(wav.getnframes()))
            assert TEXT in result,(mode,"optional-testdata",repr(result))
    print("PASS: independent optional rustyrig-testdata IFKP1/FSQ3 PCM WAVs")
else:
    print("SKIP: independent rustyrig-testdata IFKP/FSQ recordings unavailable")

print("PASS: IFKP05/1/2 and FSQ15/2/3/45/6 33-tone RX, 16/44.1/48k PCM, invalid arguments and silence")
