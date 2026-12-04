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

Throb and ThrobX currently have deterministic two-tone detection,
mode tables, 1/2/4 baud timing and forward/reverse support. AFC, timing
recovery, weak-signal robustness and independent on-air verification
are still to do. These workers are *not* claimed to be RF-proven.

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
