#!/usr/bin/env python3
"""Offline RX-only WSPR worker protocol test; no SDR or RF transmitter."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    worker = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix="rr-wspr-test-") as dirname:
        root = Path(dirname)
        fake = root / "wsprd"
        fake.write_text(
            "#!/bin/sh\n"
            "printf '%s\\n' '0000 -12 0.3 0.001500 0 K1ABC FN42 37'\n"
            "printf '%s\\n' '<DecodeFinished>'\n"
        )
        fake.chmod(0o755)
        wav = root / "260101_0000.wav"
        wav.write_bytes(b"fake wsprd does not read this")
        env = os.environ.copy()
        env["PATH"] = str(root) + os.pathsep + env.get("PATH", "")
        result = subprocess.run(
            [str(worker), "--wav", str(wav)],
            capture_output=True, text=True, check=True, timeout=15, env=env
        )
        events = [json.loads(line) for line in result.stdout.splitlines()]
        assert len(events) == 1, (events, result.stderr)
        event = events[0]
        assert event["type"] == "wspr.decode", event
        assert event["text"] == "K1ABC FN42 37", event
        assert event["snr"] == -12, event
        assert abs(event["audio_hz"] - 1500) < 0.01, event
        assert event["drift"] == 0, event
        assert event["slot"] == 0, event
        assert not list(root.glob("rrwspr*")), "temporary workspace leaked"
    print("PASS: receive-only WSPR worker emits bounded decoder JSON")


if __name__ == "__main__":
    main()
