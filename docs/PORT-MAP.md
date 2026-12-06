# Port map — WSJT-X v3.0.2 (git ccdfaf3) → libftx

Reference tree: `~/.local/opt/wsjtx` pinned to tag v3.0.2 (dev only).
One line per module; a module is **done** only when its bit-exact gate
against WSJT-X's own output passes (the gates, the vector generators and the
vectors are development material and are not part of this repository).

| libftx | WSJT-X source | status |
|---|---|---|
| `ftx_hash` | `lib/77bit/packjt77.f90` (`ihashcall`, `ihashcall_from_n8`) | done |
| `ftx_crc14` | `lib/crc14.cpp` (Boost `augmented_crc<14,0x2757>`), `lib/ft8/get_crc14.f90` | done |
| `ftx_pack77` | `lib/77bit/packjt77.f90` (`pack77`, `unpack77`, all `pack77_*`, `pack28`/`unpack28`, hash tables, free text), `lib/chkcall.f90`, `lib/fmtmsg.f90` | done |
| `ftx_ldpc` | `lib/ft8/encode174_91.f90`, `encode174_91_nocrc.f90`, `decode174_91.f90` (hybrid BP/OSD), `osd174_91.f90`, `ldpc_174_91_c_generator/parity.f90`, `lib/indexx.f90`, `lib/platanh.f90` | done |
| `ftx_fft` | `lib/four2a.f90` (FFTW3 plans, here planned once per context) | done |
| `ftx_ft8_sync` | `lib/ft8/sync8.f90`, `sync8d.f90`, `ft8_downsample.f90`, `twkfreq1.f90`, `get_spectrum_baseline.f90`, `lib/baseline.f90`, `nuttal_window.f90`, `pctile.f90`, `shell.f90`, `polyfit.f90`, `determ.f90` | done |
| `ftx_ft8_demod` | `lib/ft8/ft8b.f90` (ft8b, normalizebmet), `ft8apset.f90`, `genft8.f90` (tones), `gen_ft8wave.f90`, `subtractft8.f90`, `lib/peakup.f90`, `ft2/gfsk_pulse.f90`, stdcall | done |
| `ftx_ft8_decode` | `lib/ft8_decode.f90` (multi-pass driver, early decodes at nzhsym 41/47/50, subtraction, duplicates, jt9 line format), `lib/ft8/ft8_a7.f90` (`ft8_a7_save` table bookkeeping) | done |
| `ftx_ft8_a7a8` | `lib/ft8/ft8_a7.f90` (`ft8_a7d`, `getmsg`), `ft8_a8d.f90`, `genft8.f90`, `lib/smo121.f90`, `lib/db.f90` | done |
| `ftx_ft4` | `lib/ft4_decode.f90`, `lib/ft4/getcandidates4.f90`, `ft4_baseline.f90`, `ft4_downsample.f90`, `sync4d.f90`, `get_ft4_bitmetrics.f90`, `genft4.f90`, `gen_ft4wave.f90`, `subtractft4.f90` | done |

| transmit | `lib/ft8/genft8.f90`, `gen_ft8wave.f90` (real branch, as mainwindow.cpp transmits: 48 kHz, nsps 7680), `lib/ft4/genft4.f90`, `gen_ft4wave.f90` (48 kHz, nsps 2304) | done |

The app layer (`src/app/`, `src/ui/`) ports the QSO logic of the WSJT-X GUI
(C++/Qt, no bit-exact gate possible — verified by unit tests on the derived
behaviour and in practice):

| app | WSJT-X source | status |
|---|---|---|
| `app/messages` | `widgets/mainwindow.cpp` (`genStdMsgs`, `genCQMsg`, `stdCall`), `Radio.cpp` (`base_callsign`, `is_callsign`), `Decoder/decodedtext.cpp` (tokenizer `tokens_re`, `deCallAndGrid`, `report`), `lib/stdmsg.f90` | done (FT8/FT4 only, no contest exchanges; `genCQMsg`'s contest CQ "CQ <tag> CALL GRID" from `m_cqStr` for the contest mode) |
| `app/rx_engine` + `app/period` | `lib/decoder.f90` call sequence (nzhsym 41/47/50, `ltry_a8`) and `widgets/mainwindow.cpp` `dataSink`/`fixStop` timing (early decodes at half-symbols 41 and 47, the final at 50 = 14.4 s; FT4 at 21 = 6.05 s); `lib/ft8_decode.f90` live bail-outs (`timestamp`, 13.4 s / 14.3 s) in `ftx_ft8_decode` | done — a period we transmitted in is not decoded; which period that is, is told by the clock (key-up and unkey times against the period's UTC start), not by the order the events arrive in |
| `app/tx_engine` | `Modulator/Modulator.cpp` (start delay 0.5 s FT8 / 0.3 s FT4, late start skips into the waveform, tune tone), `widgets/mainwindow.cpp` `guiUpdate` (the Tx window, start only before 0.75 of the period) | done — TX audio over TCI to sdr-for-linux's exciter |
| `ui/window` | `widgets/mainwindow.cpp` `processMessage` (SpecOp::NONE, FT8/FT4), the Rx-frequency pane rule of `readFromStdout`, `auto_sequence` (gated on Enable TX), `cease_auto_Tx_after_QSO` after the first 73, the runaway watchdog, `write_all` (ALL.TXT Rx and Tx lines), `m_dateTimeQSOOn` and the log-on-73 rule (`logQSOTimer` after a 73/RR73 went out) | done (no Fox/Hound, no contest exchanges). Contest mode for standard-message contests is ours, not a WSJT-X special operating activity: tagged CQ, always Tx1, contest frequencies, and the partner's RR73 logs the QSO without our 73 — the branch `processMessage` carries switched off at v3.0.2 ("Always Send 73 after receiving RRR or RR73, even in contest mode"). Also ours: in contest mode our R-report goes out before RR73 when the partner rogers before a report of ours has been sent; a low-confidence a-priori decode ("?") is shown but does not drive the sequencer by itself (WSJT-X lets it); TX stops after a set number of unanswered CQs or calls; in contest mode a station that repeats its RR73 after the QSO was logged without our 73 gets one 73 |
| `app/heard` | — (WSJT-X clears the DX grid when another call is selected and looks the new one up only in `CALL3.TXT`) | ours — the grid each station sent during the session, used when the answered message carries none |
| `app/bands` | `models/FrequencyList.cpp` `default_frequency_list` (the preferred FT8/FT4 entries, 160–6 m) | done — band edges from sdr-for-linux's table; the contest frequencies are the bottom of the International FT Challenge's recommended sub-bands (its rules, not WSJT-X) |
| `app/wsjtx_udp` | `Network/NetworkMessage.hpp` (schema 3 encodings), `Network/MessageClient.cpp` (Heartbeat, Status, Decode, Clear, QSO Logged, Logged ADIF, Close; Highlight Callsign and Halt Tx in), `logbook/logbook.cpp` `QSOToADIF` | done — the log-for-linux link; gate: the datagram log-for-linux parsed on 2026-11-09 |
| `app/pskreporter` | `Network/PSKReporterIPFIX.cpp` (`buildPackets`: templates 0x50e2/0x50e3, 5-byte frequency, split at the payload limit), `Network/PSKReporter.cpp` (121 s report timer, templates in the first three UDP datagrams and hourly, a call again after 5 minutes, 2048 pending spots, UDP or TCP, eclipse dates), `widgets/mainwindow.cpp` `pskPost`/`pskSetLocal` | done — spotting to PSK Reporter, off by default; gate: 331 scenarios / 668 packets byte for byte against `buildPackets` compiled from the WSJT-X source |

Not ported on purpose: `bpdecode174_91.f90` (no caller outside the ft8var
decoder in v3.0.2; `decode174_91` carries its own BP) and
`ldpc_174_91_c_colorder.f90` (only the old (174,87) encoder uses it).

State model: `packjt77.f90` carries module `save` arrays (hash tables 10/12/22
bits, recent calls, my/dx call) and a second `*var` copy of every routine
indexed by thread. We port the non-`var` set once and keep all of that
state in an explicit context struct passed by the caller.
