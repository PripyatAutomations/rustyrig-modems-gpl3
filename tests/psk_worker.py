#!/usr/bin/env python3
"""PSK worker's real IPC receive/TX completion contract, not an RF transmitter.
Only the worker's simulated Unix sockets are used; no rig, PTT, or soundcard.
"""
import os,select,socket,subprocess,sys,time
WORKER=os.path.abspath(sys.argv[1])

for args in (["BAD"],["BPSK32"],["BPSK31","0"],
             ["BPSK31","3600"],["BPSK31","not-a-number"],
             ["BPSK31","1500","extra"]):
    proc=subprocess.run([WORKER,*args],input=b"",capture_output=True,timeout=3)
    assert proc.returncode==2,(args,proc.returncode)

def probe(command):
    rx_r,rx_w=os.pipe()
    status_worker,status_parent=socket.socketpair(socket.AF_UNIX,socket.SOCK_SEQPACKET)
    audio_worker,audio_parent=socket.socketpair(socket.AF_UNIX,socket.SOCK_STREAM)
    def remap():
        os.dup2(status_worker.fileno(),3)
        os.dup2(rx_r,4)
        os.dup2(audio_worker.fileno(),5)
    process=subprocess.Popen([WORKER,"BPSK31","1500"],stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,stderr=subprocess.PIPE,preexec_fn=remap,
        close_fds=False)
    os.close(rx_r)
    status_worker.close();audio_worker.close()
    status_parent.setblocking(False);audio_parent.setblocking(False)
    received=bytearray();done=False
    try:
        process.stdin.write(command);process.stdin.flush()
        limit=time.monotonic()+14
        while time.monotonic()<limit:
            readable,_,_=select.select([status_parent,audio_parent],[],[],0.2)
            for sock in readable:
                try: data=sock.recv(65536)
                except BlockingIOError:continue
                if sock is status_parent and b"TX_DONE" in data:done=True
                if sock is audio_parent and data:received+=data
            if done and len(received)>2048:break
            assert process.poll() is None,("premature exit",process.returncode)
        assert done,("missing TX_DONE",len(received))
        assert len(received)>2048,("no TX PCM",len(received))
        assert len(received)%2==0
    finally:
        process.stdin.close()
        os.close(rx_w)
        status_parent.close();audio_parent.close()
        try:process.wait(timeout=4)
        except subprocess.TimeoutExpired:process.kill();process.wait()
        process.stdout.close();process.stderr.close()

probe(b"TX CQ TEST\n")
probe(b"START\nDATAHEX 43512054455354\nEND\n")
print("PASS: GPLv3 PSK31 worker validates mode, drains TX samples and reports TX_DONE")
