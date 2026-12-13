#!/usr/bin/env python3
"""Offline worker ABI smoke tests with mock upstream Node/WASM modules.

The real upstream decoders must still be installed and tested with known RF
recordings. This fixture verifies validated modes, FD4 PCM consumption,
FD1 JSON emission, and that FD5/PTT are not required for receive-only work.
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
if shutil.which("node") is None:
    raise SystemExit("SKIP: node not installed (optional GPLv3 decoder runtime)")

with tempfile.TemporaryDirectory(prefix="rrmodem-node-test-") as name:
    base = Path(name)
    wrappers = {
        "mt63": ROOT / "mt63/rrmodem-mt63.mjs",
        "pskr": ROOT / "fldigi/rrmodem-fldigi.mjs",
        "psk8": ROOT / "fldigi/rrmodem-fldigi.mjs",
    }
    shutil.copyfile(ROOT / "packaging/node-runtime.package.json",
                    base / "package.json")
    for engine, source in wrappers.items():
        dest = base / f"rrmodem-{engine}"
        shutil.copyfile(source, dest)
        dest.chmod(0o755)

    runtime = base / "mt63.mjs"
    runtime.write_text("""
export class MT63rx {
  constructor() {}
  processAudioResample(samples, rate) {
    return samples.length > 0 && rate > 0 ? "CQ TEST" : "";
  }
}
export class MT63tx {
  encodeString(text) { return new Float32Array(text.length); }
}
""")

    web = base / "fldigi-web/web"
    web.mkdir(parents=True)
    (base / "fldigi-web/package.json").write_text('{"type":"module"}\n')
    (web / "fldigi-core.js").write_text("""
export default async function createCore() {
  return {
    UTF8ToString: (text) => text,
    _web_modes: () => JSON.stringify([
      {id:1,name:"PSK125R",enabled:true},
      {id:2,name:"8PSK125",enabled:true}
    ])
  };
}
""")
    (web / "decoder-session.js").write_text("""
export function createDecoderSession(core, callback) {
  return {
    handle(msg) {
      if (msg.type === "audio" && msg.samples.length > 0)
        callback({type:"decoded",text:"HELLO"});
    },
    dispose() {}
  };
}
""")
    (web / "fldigi-core.wasm").write_bytes(b"")

    env = os.environ.copy()
    env.update(RR_MT63_MODULE_PATH=str(runtime),
               RR_FLDIGI_WEB_PATH=str(base / "fldigi-web"))

    def receive(engine, args):
        # The shell duplicates its stdin pipe to the protocol's reserved
        # FD4 before Node starts. Python preexec_fn + pass_fds can lose that
        # mapping (or inherit an unrelated descriptor) in subprocess cleanup.
        worker = subprocess.Popen(
            ["/bin/sh", "-c", 'exec 4<&0; exec "$@"', "sh",
             str(base / f"rrmodem-{engine}"), *args],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, env=env)
        worker.stdin.write(bytes([0, 8]) * 256)
        worker.stdin.close()
        worker.stdin = None
        output, errors = worker.communicate(timeout=12)
        assert worker.returncode == 0, (engine, worker.returncode, errors.decode(errors="replace"))
        return [json.loads(line) for line in output.decode().splitlines()]

    for engine, args, event in [
        ("mt63", ["1000S", "16000"], "mt63.decode"),
        ("pskr", ["PSK125R", "48000", "1500"], "pskr.decode"),
        ("psk8", ["8PSK125", "44100", "1500"], "psk8.decode"),
    ]:
        events = receive(engine, args)
        assert events and events[0]["type"] == event, (engine, events)
        assert events[0]["text"], (engine, events)
        bad = subprocess.run([str(base / f"rrmodem-{engine}"), "INVALID"],
                             capture_output=True, env=env, timeout=10)
        assert bad.returncode == 2, (engine, bad.returncode, bad.stderr)

print("PASS: MT63, PSKR and 8PSK worker PCM/JSON and invalid-mode gates")
