# fldigi modem expansion backlog

This is the GPLv3+ implementation repository, separate from RustyRig's
GPLv2-only client/server libraries. Workers are subprocesses launched
through the public FD4 PCM / FD1 event boundary.

## Current implementations

| Family | Receiver | Verification | TX |
| --- | --- | --- | --- |
| PSK31/63/125, B/QPSK | Standalone libpsk worker | Loopback + FD3/FD5 contract | Experimental host-authorized open-protocol TX only |
| Olivia | Jalocha dependency worker | Existing worker smoke tests | Experimental host-authorized open-protocol TX only |
| Contestia | Jalocha 6-bit decoder | 16/44.1/48 kHz synthetic AWGN/test fixtures | No |
| DominoEX5/11/16/22 | 18-tone differential Varicode | Synthetic tones + reverse | No |
| Throb 1/2/4, ThrobX 1/2/4 | 9/11-tone pair detector | Dual-tone synthetic + burst reacquisition | No |
| IFKP 0.5/1/2 | 33-tone differential Varicode | Independent synthetic PCM + optional rustyrig-testdata | No |
| FSQ 1.5/2/3/4.5/6 | 33-tone differential Varicode | Independent synthetic PCM + optional rustyrig-testdata | No |
| RSID | 15-symbol Reed–Solomon identity | Primary+extended synthetic mode IDs | **Never: identification receiver only** |

**Receiver exists** does not mean that all fldigi modes in that family,
or any secondary features such as images or interactive protocols, work.

## Next receive targets

| Priority | Target | Work needed |
| --- | --- | --- |
| 1 | MT63-500/1000/2000, short/long interleave | 64-carrier differential FFT, Walsh deinterleave, carrier AFC; independent fldigi-compatible waveform and real-air tests |
| 1 | FSKHell 105/245, SlowHell, Hell80, X5/X9 | Share existing progressive raster events; verify exact glyph timing, scaling and modulation per variant |
| 1 | IFKP picture and FSQ directed-message frame decoding | Reuse existing 33-tone detector; add independent frame parser, bound image events, integrate shared SSTV/WEFAX viewer |
| 2 | MFSK8/11/22/31/128 variants | Verify tone/baud/FEC/interleaver specifics; do not assume MFSK16 mappings apply to every variant |
| 2 | DominoEX44/88 and DominoEX Micro | Mode-specific symbol rates, spectrum and synchronization |
| 2 | THOR25×4, 50×1, 50×2, 100 and Micro | Mode-specific IFK+/FEC and interleaver, then AFC/timing recovery |
| 2 | BPSK/QPSK250/500/1000, PSK8, PSKR and multicarrier PSK | Distinct FEC and clock recovery; don't advertise as existing libpsk modes |
| 2 | OFDM500/750/2000 family | FFT synchronization, coded interleaving, pilot CFO; independent all-rate receive tests |
| 3 | ALE/packet/other proprietary signaling | **Passive identification and decode only**. Explicit no-FD5/no-PTT policy regardless of protocol documentation |

## Acceptance criteria for adding a decoder

1. No GPLv3 implementation or protocol table is copied into GPLv2
   `rustyrig-fw`. Only worker names, public arguments and event metadata
   cross the process boundary.
2. Decoder must accept FD4 signed mono S16LE at 16k, 44.1k and 48k
   whenever the signal bandwidth allows it. The input rate must be
   genuine: do not upsample a 16k stream just to claim a 48k path.
3. Mode catalog entry is receive-only by default. All output goes
   through bounded FD1 messages and structured `<mode>.decode`/
   `rsid.detect` events; scripts can subscribe without GTK.
4. Test generator produces its own independent PCM waveform, with
   silence/noise, wrong modes/rates, multiple bursts, clock error
   and at least one real external fldigi waveform before calling
   a decoder interoperable. Generated persistent WAV assets belong
   in the **opt-in** `rustyrig-testdata` package.
5. A future transmit implementation needs an independently reviewed
   open protocol, valid license, authorized host FD5 PCM route and a
   separate PTT lease. A proprietary/closed protocol may **never**
   gain TX even if an RX decoder exists.
6. Only tested modes should be listed in user presets. RSID detection
   can show hundreds of identifiers without implying that a payload
   decoder is installed for each identifier.

## References

- fldigi, W1HKJ contributors: `src/rsid/`, `src/mt63/`, `src/feld/`,
  `src/ifkp/`, `src/fsq/`, `src/mfsk/`, `src/thor/`,
  `src/dominoex/`, `src/psk/`.
- Every imported code table and adaptation needs a per-file GPLv3+
  provenance notice and retained credit. License ambiguity defaults
  to separate packaging, not GPLv2 linking.
