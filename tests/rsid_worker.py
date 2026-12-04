#!/usr/bin/env python3
"""Independent offline RSID 15-tone-symbol test sequences.
No keying, audio device, transmit worker or FD5. Only FD4 RX pipe.
"""
import json,math,os,random,struct,subprocess,sys
WORKER=os.path.abspath(sys.argv[1])
INDICES=(2,4,8,9,11,15,7,14,5,10,13,3)
SPACING=11025/1024
SYMBOL=1024/11025
def gf(a,b):
    result=0
    for _ in range(4):
        if b&1:result^=a
        b>>=1;a<<=1
        if a&16:a^=0x13
    return result&15
def encode(identifier):
    symbols=[identifier>>8,(identifier>>4)&15,identifier&15]+[0]*12
    for power in INDICES:
        for j in range(14,0,-1):
            symbols[j]=symbols[j-1]^gf(symbols[j],power)
        symbols[0]=gf(symbols[0],power)
    return symbols
def stimulus(ids,rate):
    samples=bytearray()
    clock=0
    randomizer=random.Random(95)
    def silence(seconds):
        nonlocal clock
        n=round(seconds*rate)
        samples.extend(bytes(2*n))
        clock+=n
    silence(.3)
    for ident in ids:
        silence(5*SYMBOL)
        for number in encode(ident):
            frequency=1500+(number-7)*SPACING
            n=round(SYMBOL*rate)
            for k in range(n):
                t=(clock+k)/rate
                value=12500*math.sin(2*math.pi*frequency*t)+randomizer.gauss(0,25)
                samples.extend(struct.pack("<h",max(-32768,min(32767,int(value)))))
            clock+=n
        silence(9*SYMBOL)
    return bytes(samples)

def decode(data,rate):
    rd,wr=os.pipe()
    def bind_fd4():
        if rd!=4:os.dup2(rd,4)
        os.set_inheritable(4,True)
    process=subprocess.Popen([WORKER,"1500",str(rate)],
        stdin=subprocess.DEVNULL,stdout=subprocess.PIPE,stderr=subprocess.PIPE,
        close_fds=False,preexec_fn=bind_fd4)
    os.close(rd)
    try:
        for j in range(0,len(data),6144):
            os.write(wr,data[j:j+6144])
        os.close(wr);wr=-1
        stdout,stderr=process.communicate(timeout=70)
        assert process.returncode==0,(rate,stderr[-800:])
        return [json.loads(x) for x in stdout.splitlines()]
    finally:
        if wr>=0:os.close(wr)
        if process.poll() is None:process.kill();process.wait()

for args in (["-20"],["0"],["5001"],["1500","44101"],
             ["1500","22050"],["1500","16000","extra"]):
    p=subprocess.run([WORKER,*args],capture_output=True,timeout=3)
    assert p.returncode==2,(args,p.returncode)
for mode,identifier,rate in (
    ("BPSK31",1,16000),("RTTY_45",39,44100),
    ("THROB_2",44,48000),("MFSK16",57,16000)
):
    events=decode(stimulus([identifier],rate),rate)
    assert len(events)==1,(mode,rate,events)
    e=events[0]
    assert e["mode"]==mode,(mode,e)
    assert e["type"]=="rsid.detect" and e["rsid"]==identifier
    assert not e["extended"] and e["center_hz"]==1500
    assert e["symbol_errors"]<=2
events=decode(stimulus([6,1171],16000),16000)
assert len(events)==1 and events[0]["rsid"]==1171,events
assert events[0]["mode"]=="IFKP" and events[0]["extended"],events
assert not decode(bytes(16000*2*2),16000)
print("PASS: 202 fldigi RSID labels, primary BPSK/RTTY/THROB/MFSK, extended IFKP, 16/44.1/48k RX-only")
