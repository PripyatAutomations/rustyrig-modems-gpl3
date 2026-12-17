# RustyRig optional GPLv3 modem workers

This repository is intentionally separate from GPLv2 **rustyrig-fw**.
The workers are independent executables, not libraries linked into the core.
The core's worker registry, routing and UI are GPLv2-only; when these optional
executables are installed, the existing launcher discovers them under
`/usr/libexec/rustyrig/modems/`.

## Workers

| Executable | Modes | Current capability |
| --- | --- | --- |
| `rrmodem-domino` | DominoEX5/11/16/22, including reverse | RX only; native 16/44.1/48k FD4 |
| `rrmodem-contestia` | Contestia 4–64 tones, 125–2000 Hz | RX only; native 16/44.1/48k FD4, 8k bandlimited DSP |
| `rrmodem-throb` | Throb1/2/4 and ThrobX1/2/4, including reverse | **Experimental RX only**, native 16/44.1/48k FD4 |
| `rrmodem-olivia` | Olivia (4–64 tones, 125–2000 Hz) | RX and existing experimental TX; only with explicit host TX/PTT authorization |
| `rrmodem-psk` | BPSK31/63/125, QPSK31/63/125 | RX and separately gated open-protocol TX |
| `rrmodem-ifkp` | IFKP0.5/1/2 | Experimental text RX only, native 16/44.1/48k FD4 |
| `rrmodem-fsq` | FSQ1.5/2/3/4.5/6 | Experimental text RX only, native 16/44.1/48k FD4 |
| `rrmodem-rsid` | 145 primary + 57 extended RSID mode identifiers | Experimental mode-identification RX only, native 16/44.1/48k FD4 |
| `rrmodem-wspr` | WSPR-2 | Experimental RX-only: 16 kHz FD4, two-minute UTC windows, downstream `wsprd` executable; no FD5/PTT |
| `rrmodem-pi4` | PI4 4-FSK/6 baud, 146 symbols, known beacon call | Experimental **known-call matched** RX only; native 16/44.1/48 kHz FD4 |

The receiver workers publish bounded newline-delimited `domino.decode`,
`contestia.decode` and `throb.decode` JSON records to FD1. FD4 is
mono signed 16-bit little-endian PCM. Only the open-protocol PSK and Olivia workers offer FD5 TX samples. **Nothing in this
package may directly key a rig or operate a transmit audio device.**
Core TX/permission/band-plan safety policy remains authoritative.

Contestia accepts the genuine audio capture clock as its third argument:
`rrmodem-contestia 8 250 48000`. Its native-rate receive adapter
filters before conversion to the upstream 8k DSP clock; FD5 remains absent.

IFKP and FSQ use the same independent 33-tone differential symbol detector,
with distinct original fldigi GPLv3 receive-code tables and protocol framing.
Their mode arguments are `IFKP05`, `IFKP1`, `IFKP2` and `FSQ15`,
`FSQ2`, `FSQ3`, `FSQ45`, `FSQ6`. They decode plain text events only.
**IFKP picture reception, FSQ directed-message parsing, symbol clock recovery,
AFC, and real-world interoperability remain unverified.** They have no FD5
or rig PTT logic, and must not be advertised as TX capable.

RSID receives 15-symbol, 16-tone Reed–Solomon identifier bursts ahead of
many fldigi transmissions, identifying mode labels without decoding the
mode's payload. The GPLv3 codebook covers **202 primary and extended
identifiers**. The worker emits bounded `rsid.detect` events containing
`mode`, `rsid`, `center_hz`, `extended`, `symbol_errors` and a score.
It does **not** switch RustyRig modes automatically, transmit an RSID,
or imply that every identified mode has an installed decoder.
The first receiver is tuned to an explicit center and accepts roughly
±a symbol-bin tuning tolerance, rather than scanning an entire waterfall;
wideband detection and live-RF robustness are future work.

OZ7IGY's [Next Generation Beacon](https://www.oz7igy.dk/) runs
PI4 + CW + carrier on a repeating 60-second UTC cadence. The experimental
`rrmodem-pi4` process recognizes a **known expected callsign** (default
`OZ7IGY`) by correlation against the published 146-symbol PI4 reference.
It is not yet a general Viterbi/Fano decoder of arbitrary unknown calls;
AFC, distant/weak station acquisition, robust real-air testing, and an
automatic full-minute PI4/CW/carrier analyzer are future work. Its arguments
are `[CALL=OZ7IGY] [carrier_hz=800] [16000|44100|48000]`,
and the receiver emits structured `pi4.decode` events with the expected
call, `matched_symbols` and `match_quality`. There is **no TX**.

For a USB receiver, set the VFO 800 Hz **below** the nominal OZ7IGY
carrier frequency (e.g. 28.270200 MHz dial for 28.271000 MHz RF),
then feed its 16/44.1/48 kHz S16LE mono audio into FD4. During the CW
portion, the separate GPLv2 `rrmodem-cw` worker can decode FSK
Morse with `12 800 <RATE> 250` or `12 800 <RATE> 400`. Its
independently synthesized one-minute recordings live **only** in the
optional `rustyrig-testdata` package.

Throb and ThrobX currently have deterministic two-tone detection,
mode tables, 1/2/4 baud timing and forward/reverse support. AFC, timing
recovery, weak-signal robustness and independent on-air verification
are still to do. These workers are *not* claimed to be RF-proven.

## Optional native GNU Radio worker

`rrgnuradio` is a **separate GPLv3-or-later executable**, built only on
request. It does not link `librustyrig` or load Python.

On Debian Trixie:

```sh
sudo apt install gnuradio-dev
make rrgnuradio
make test-gnuradio
sudo make install WITH_GNURADIO=yes
```

Normal `make`, default Debian packages, and the ordinary modem worker
selection are unchanged. The optional binary installs to
`/usr/libexec/rustyrig/rrgnuradio`.

The worker communicates solely using RRGR v1 32-byte binary headers
and RRGI v1 PREPARE manifests on stdin/stdout. It has an explicit
PREPARE → PREPARED → ACTIVATE → DATA → STOP lifecycle, bounded buffers,
strict frame/sample-rate validation and a supervised GNU Radio 3.10
scheduler. Only the host can decide to start the executable.

**First capability:** one CF32LE I/Q input (signal type 7), one F32LE
REAL output (signal type 8), exact same sample clock, linear connected
islands of `gr:complex_to_mag`, `gr:complex_to_real`,
`gr:quadrature_demod_cf`, and `gr:multiply_const_ff`. The latter uses
a fixed unity gain until the typed property transport is available.
These blocks are real GNU Radio C++ components, not emulated DSP.
`gr:complex_to_mag` provides an AM-envelope starting point;
`gr:complex_to_real` is **not** a complete SSB demodulator.
No FIR/DDC tuning, arbitrary topologies, multiple boundaries, PCM
format conversion, transmit processing or hardware access are claimed.

Input DATA frames are limited to 8,192 complex samples, contain two
little-endian IEEE float32 values per I/Q sample, and must be monotonic
in sequence number. Output DATA uses little-endian float32. On a
discontinuity the flowgraph restarts to avoid carrying filter/demod
state across unrelated capture epochs. Only a successfully prepared
island is allowed to activate. The worker cannot open a radio or grant
PTT. Incorrect manifests and unsupported plugin names fail closed.

`make test-gnuradio-wire` verifies the standalone protocol parser
without GNU Radio installed. `make test-gnuradio` also launches the
actual native scheduler for an IQ→magnitude synthetic signal test.
These tests require a configured GNU Radio toolchain for the latter;
no GUI or physical SDR is involved.

**Still to integrate:** a client/server host-side worker supervisor,
typed provider properties in the PREPARE manifest, stream bridge and
clocks, full host authorization and revisioned graph activation.
Building this worker does not make a schematic automatically executable.

## Optional MT63 and PSK Robust / 8PSK RX adapters

The three existing GPLv3 Node bridges are **experimental RX only** and
separately opt-in via rrpk `menuconfig` (MT63, PSKR, 8PSK).
The Debian binary installs each wrapper only when its positive
`pkg.rustyrig.gpl3.mt63`, `.pskr`, or `.psk8` build profile is selected.
The actual decoder engines are **not** bundled or fetched automatically.

- `rrmodem-mt63`: Node + a separately installed `@hamstudy/mt63`
  module. Install it in `/usr/libexec/rustyrig/modems/node_modules/`
  or point `RR_MT63_MODULE_PATH` at an absolute ES module source file.
  Use modes `500S/L`, `1000S/L`, `2000S/L`.
- `rrmodem-pskr` and `rrmodem-psk8`: Node + a separately installed
  GPLv3 `fldigi-web` runtime. Set `RR_FLDIGI_WEB_PATH` to its root,
  default `/usr/share/rustyrig/fldigi-web`. It must contain
  `web/fldigi-core.js`, `web/fldigi-core.wasm`, and
  `web/decoder-session.js`.

Each accepts PCM16 little-endian mono on FD4 at its declared 16, 44.1
or 48 kHz rate and emits JSONL decode records on FD1. RustyRig checks
that the external runtime is present before offering launch. No FD5, PTT,
rig access or transmit permissions are granted.

To exercise process/IPC behavior *without* installing the upstream DSP:

```sh
python3 tests/optional_node_workers.py
```

These deterministic mock-DSP smoke tests do not prove on-air decoding
or upstream decoder compatibility. Test known-good RF recordings before
calling a mode production-ready.

## Build and test

```sh
make -j"$(nproc)"
make test
sudo make install
```

The build fetches `jfrancis42/libpsk` and `jfrancis42/olivia-modem` into `ext/`
when absent, without overwriting existing checkouts. Tests generate
synthetic PCM only; fixture generators never connect to FD5 or PTT.

To build an installable Debian package from rrpk:

```sh
cd rrpk
./update-all.sh
./build-debs.sh --with-client
```

`rrpk` discovers this repo once it has Debian packaging. The source package
`rustyrig-modems-gpl3` installs independent files only. The GPLv2
`rustyrig-modems` package must not ship duplicates of these executables.

**Offline/reproducible Debian builds:** the upstream Jalocha SDK must
already be present under `ext/olivia-modem`. A separate vendored source
tarball, signed release source or Debian SDK package is preferable to
network fetches during distribution builds.

## License provenance

* DominoEX uses fldigi's GPL-3-or-later Varicode table with attribution
  in `domino/domino-varicode.h`.
* Throb/ThrobX character/pair mapping follows fldigi's GPL-3-or-later
  implementation (W1HKJ contributors), with attribution in the worker.
* Contestia uses Jalocha's GPLv3 DSP algorithm through the external
  `olivia-modem` source dependency.
* PI4 known-message receive and reference vector use OZ2M's published PI4 protocol and OZ7IGY example, isolated under GPLv3.
* RSID labels and GF(16) receive encoding follow fldigi GPLv3-or-later `src/rsid/rsid.cxx` and `src/rsid/rsid_defs.cxx`, W1HKJ/M0GLD/VK2ETA contributors.
* IFKP and FSQ character mappings are adapted from fldigi's GPLv3-or-later `ifkp_varicode.cxx` and `fsq_varicode.cxx` (Dave Freese W1HKJ, Murray Greenman ZL1BPU).
* Olivia uses `jfrancis42/olivia-modem`, marked GPL-3-or-later.
* PSK uses `jfrancis42/libpsk`. Its README has conflicting license statements (MIT in the introduction and source comments, GPL-3.0 in the license section). Until an authoritative clarification is obtained, this standalone worker treats it conservatively as GPLv3.

See `LICENSE`. The core source does not copy or link these implementations.
This process boundary does not by itself settle every distribution/license
question; package provenance and notices should be reviewed before release.

## Future decoding/TX

A decoder's presence **never grants transmit rights**. Proprietary/closed
mode implementations may be passive decoders only. Every future TX worker
requires independently verified open licensing and protocol access,
amateur-band regulatory review, and explicit capability/permissions
enforced in the GPLv2 application. Synthesized test waveforms are not
permission to transmit.

## WSPR receive-only worker

The `rrmodem-wspr` worker consumes 16 kHz mono S16LE from FD4, collects
UTC-aligned 120-second slots, resamples to 12 kHz and invokes the standalone
GPLv3 `wsprd` command on a private temporary WAV. The expensive decoder runs
in a separate process; it never holds up the client audio delivery thread.
The worker also accepts `OFFSET_MS +/-N` on its stdin control channel, using RustyRig's session-only digimode UTC correction without changing the OS clock.
Successful hits are emitted as JSON (`wspr.decode`) containing `slot`,
`snr`, `dt`, `audio_hz`, `drift`, and `text`. The audio frequency is
relative to the receiver dial, normally around 1500 Hz; it is not a dial MHz.

Runtime dependency: install `wsprd` (provided by the WSJT-X package on
Debian-family systems; `sudo apt install wsjtx`). The worker itself builds
without the WSJT-X source tree. The Debian package recommends `wsjtx`.
No RF transmit components or rig control are implemented.

Run `make test-wspr` for a deterministic JSON integration test with a mock
`wsprd` executable; it does not prove weak-signal decoding sensitivity.
For actual decoder validation, run `rrmodem-wspr --wav YYMMDD_HHMM.wav`
with a known-good 12 kHz mono 16-bit WSPR WAV (under a receiver-only setup).

Limitations: the first and any discontinuous UTC slot are not guaranteed to
have enough PCM for decoding, and the PCM read path currently uses wall-clock
slot boundaries rather than per-frame source timestamps. Near-live recordings
and the two-minute buffer need further tests with dropped packets, receiver
clock drift and weak signals. For now TX remains explicitly disabled.
