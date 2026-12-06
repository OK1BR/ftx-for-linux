# FTX for Linux

**A native GTK4/libadwaita FT8 and FT4 program for Linux — the WSJT-X
decoders, ported to C, in one window built for a TCI radio.** The
digital-modes member of the family around
[`sdr-for-linux`](https://github.com/OK1BR/sdr-for-linux) (SDR transceiver),
[`skimmer-for-linux`](https://github.com/OK1BR/skimmer-for-linux) (CW/RTTY
skimmer) and [`log-for-linux`](https://github.com/OK1BR/log-for-linux)
(logbook).

It connects to a **TCI server** and needs nothing else from the radio:
receive audio, transmit audio, keying, the dial and the mode all travel over
that one connection — no virtual sound card, no CAT port, no rig-control
daemon. A finished QSO goes to the logbook over the WSJT-X UDP protocol, and
the logbook's worked-before answers come back into the decode lists.

```
sdr-for-linux (TCI server) ──RX audio──► ftx-for-linux ──► FT8 / FT4 decoders (WSJT-X 3.0.2, ported to C)
        ▲                                      │
        └─── key, TX audio, dial, mode ◄───────┤
                                               ├──► log-for-linux   QSO Logged ►  ◄ worked before, new DXCC
                                               └──► PSK Reporter    reception reports (optional, off by default)
```

> **Status: 0.1.0 — on the air.** The decoders give WSJT-X's own decodes,
> line for line, on the reference recordings (see [Design](#design)). The
> program has been in use at OK1BR since its first QSO on 2026-11-09
> (14.080 FT4) on an ANAN G2E behind `sdr-for-linux`, and its contest mode
> was worked in the **FT Challenge 2026**. Not seen live yet: a TCI server
> other than `sdr-for-linux`, and PSK Reporter over UDP (TCP is the one in
> use).

![FTX for Linux — FT8 on 20 m in the FT Challenge 2026: a contest QSO just logged to Log for Linux](docs/img/main-window.png)

*Twenty metres in the FT Challenge 2026. The Rx frequency pane on the right
holds one whole contest QSO, newest line first: the station's CQ, three calls
to it, its report, our R-report and its RR73 — and the QSO has just gone to
Log for Linux. The callsigns on the waterfall are the stations decoded in
each period; B4 marks a station already in the log on this band and mode.*

## What it does

- **Decodes FT8 and FT4 as WSJT-X does.** The decoders are WSJT-X 3.0.2's,
  ported by hand from Fortran to C: depth 1–3, a-priori decoding with my call
  and the DX call, multi-pass signal subtraction, the a7/a8 decodes, and the
  **complete 77-bit message set** — every message type is shown, contest and
  DXpedition messages included.
- **Decodes while the period is still running.** FT8 is decoded in WSJT-X's
  three stages (11.8, 13.5 and 14.4 s into the period), so the first lines
  are on the screen before the period ends and the answer is ready for the
  next one.
- **One window.** A waterfall that carries the callsign of every decoded
  station on its trace, the *Band activity* and *Rx frequency* lists operators
  know from WSJT-X, and a console that says whom you are working, what goes
  on the air next and whether the transmitter is off, armed or on the air.
- **The WSJT-X auto-sequencer.** Double-click a decode to answer it, or press
  *Call CQ*; the sequencer walks the QSO through grid, report, R-report and
  RR73/73 from what the other station sends, and switches TX off when the QSO
  is complete.
- **Transmits over TCI.** The FT8/FT4 waveform is the one WSJT-X generates,
  streamed to the radio as TX audio with WSJT-X's timing; *Tune* sends a
  steady tone on the Tx frequency.
- **Stops by itself.** TX switches off after 10 unanswered CQs, after 4 calls
  to a station that does not answer, or when the same message has gone out
  for 6 minutes — each limit is a setting — and the console says why. Esc
  halts a transmission at once.
- **Band switcher.** One drop-down tunes the radio to the FT8 or FT4 working
  frequency of the band (WSJT-X's defaults, editable) and puts it into DIGU.
- **Contest mode** for contests worked with the standard messages — grid and
  report, as in the FT Challenge: a tagged CQ (`CQ FTC OK1BR JO60`), the
  contest's own frequencies, and the short contest QSO. See
  [Contest mode](#contest-mode).
- **Country, distance and bearing.** The DX station's DXCC entity stands
  after the message in the lists, and the console shows its grid, distance,
  bearing and country (AD1C's `cty.dat`).
- **Logbook integration** with
  [`log-for-linux`](https://github.com/OK1BR/log-for-linux): the QSO is
  logged the moment it is complete, stations already worked on this band and
  mode are marked *B4*, and a station from a DXCC entity that is not in the
  log on this band and mode gets a *new DXCC* tag.
- **PSK Reporter spotting**, as WSJT-X does it — off until you switch it on.
- **Command-line tools** on the same decoders: `ftx-decode` (WAV files),
  `ftx-rx` (live, text only) and `ftx-record` (period recorder).

It does **not** do Fox/Hound, does not send the contest exchanges that have
message types of their own (Field Day, RTTY Roundup, EU VHF, WW Digi — it
decodes and shows them), and knows no other WSJT-X mode than FT8 and FT4.
The radio link is TCI only: there is no sound-card and CAT path.

The program transmits only when you tell it to — *Enable TX*, *Call CQ*,
*Tune*, or a double-click on a station — and nothing leaves the machine for
the network unless you switch PSK Reporter on.

## Requirements

- A running **TCI server** with RX audio and TX audio.
  [`sdr-for-linux`](https://github.com/OK1BR/sdr-for-linux) is the tested
  one. No other TCI server has been tried, and the pacing of the transmit
  audio is matched to `sdr-for-linux`.
- The **computer clock within about a second of UTC** — any running time
  synchronisation (systemd-timesyncd, chrony) does it. The status bar shows
  the mean time offset of the decoded stations and warns when the clock looks
  off.
- Linux with GTK 4 (≥ 4.12), libadwaita (≥ 1.5), GLib/GIO, libwebsockets and
  FFTW (single and double precision).
- Optional: [`log-for-linux`](https://github.com/OK1BR/log-for-linux) for
  logging and the worked-before marks.

## Install

Pick whichever fits your distribution — the
[Releases page](https://github.com/OK1BR/ftx-for-linux/releases) carries
prebuilt packages for every release, and Arch has an AUR package:

- **AppImage** (any current distro, glibc 2.43+): download, `chmod +x FTX_for_Linux-*.AppImage`,
  run. Everything bundled, nothing to install.
- **Ubuntu 26.04+**: `sudo apt install ./ftx-for-linux_*.deb`
- **Fedora 44+**: `sudo dnf install ./ftx-for-linux-*.rpm`
- **Arch Linux (AUR)** — [`ftx-for-linux`](https://aur.archlinux.org/packages/ftx-for-linux):
  `paru -S ftx-for-linux` (or `yay -S ftx-for-linux`). Builds the tagged
  release from source through the [PKGBUILD](packaging/PKGBUILD); without a
  helper: `git clone https://aur.archlinux.org/ftx-for-linux.git && cd
  ftx-for-linux && makepkg -si`

Both distro packages are install-tested in clean containers before they are
attached to a release.

The newest release is **0.1.0**. Newer than that release, and so far only in
a build from source: the connection over `sdr-for-linux`'s Unix socket,
PSK Reporter spotting, the limits on unanswered calls, the choice of the TX
period, and contest mode.

## Build from source

C99 compiler, `meson`/`ninja`, and development files for **GTK 4**
(≥ 4.12), **libadwaita** (≥ 1.5), **GLib/GIO**, **libwebsockets** and
**FFTW3** (single and double precision).

Arch: `pacman -S --needed gcc meson gtk4 libadwaita glib2 libwebsockets fftw`
(equivalent `-dev`/`-devel` packages on other distributions).

```sh
meson setup build
meson compile -C build
./build/ftx-for-linux
```

Install into the user prefix (desktop file, icons, AppStream metainfo,
`cty.dat` and the licence text included — the app shows up in the app
grid):

```sh
meson setup build --prefix=$HOME/.local
meson compile -C build
meson install -C build
```

## Connecting to the radio

Start the TCI server first, then FTX. The **Monitor** button in the header
connects and disconnects; with *Connect at start* (Preferences › Radio) the
connection is made when the program starts.

With nothing set in **Preferences › Radio** FTX looks for `sdr-for-linux` on
this machine — over its Unix socket
(`$XDG_RUNTIME_DIR/sdr-for-linux/tci.sock`) first, then over TCP at
`ws://127.0.0.1:40001`. A radio elsewhere, or another TCI server, goes into
the Address row as `ws://host:port`; a socket in another place as
`unix:/path`.

The header shows the radio's dial frequency, band and mode as the server
reports them. Choosing a band in the drop-down tunes the radio to that band's
working frequency for the selected mode and switches it to DIGU; turning the
dial on the radio moves the drop-down along and changes nothing on the radio.

**Before the first transmission:** the transmit power is the radio's — set
the drive for the band in `sdr-for-linux` — and FTX refuses to key unless
the radio reports DIGU or USB (a switch in Preferences › Radio). The TX audio
level (90 % of full scale by default) is in the same place.

## Using the window

**Header** — dial, band and mode of the radio on the left (with a
`CONTEST` badge while contest mode is on); on the right the Normal / Contest
switch, the band, FT8 / FT4, Monitor and the menu (Preferences, Clear decodes,
About).

**Waterfall** — the audio passband, newest row on top. Each period carries
its UTC time on the right and the callsigns of the stations decoded in it on
their traces; a station calling CQ is green. Two markers show the Rx and the
Tx frequency. The line under the waterfall is the period clock: it fills
during the period and turns red in the periods in which you transmit.

| Action | Effect |
| --- | --- |
| Click | Set the Rx frequency |
| Right click, or Shift + click | Set the Tx frequency |
| Ctrl + click | Set both |

**Console** — on the left the station you are working: call, grid, distance,
bearing and country, the report you send and the one you received, and
*Log QSO* to log by hand. On the right the transmitter: a badge that reads
`RX`, `ARMED` (TX enabled, waiting for your period), `ON AIR` or `TUNE`,
the message that goes out next, and four buttons — *Call CQ*, *Enable TX*,
*Halt TX*, *Tune*. *TX even / TX odd* chooses the period you transmit in; a
double-click on a station sets it to the period opposite that station's. The
`TxN · Hz` button opens the rest: the six standard messages Tx1–Tx6, the
auto-sequence switch, the Tx frequency with *Hold* and *Tx = Rx*, and the DX
call and grid by hand for a sked.

**Decode lists** — *Band activity* shows every decode, period by period;
*Rx frequency* shows what happens on your Rx frequency, every message to or
from your call, and your own transmissions. The columns are WSJT-X's: UTC,
SNR, DT, audio frequency, message.

| Mark | Meaning |
| --- | --- |
| Green line | A CQ |
| Highlighted line, `→ me` | A message to your call |
| `B4`, dimmed | The station is in the log on this band and mode |
| `new DXCC` | The station's entity is not in the log on this band and mode |
| `a1` … `a8` | An a-priori decode, as WSJT-X marks it |
| `?` | A low-confidence a-priori decode |

Double-click a decode to answer that station: it becomes the DX station, the
right message is selected, and — with *Double-click enables TX* on, the
default — calling starts in your next period. A `?` decode is shown but
never drives the sequencer by itself; a double-click on the line uses it.

**Keys** — Esc halts TX, Ctrl+, opens Preferences, Ctrl+Q quits.

**Status bar** — UTC, the clock check (mean DT of the last period), the
receive state and the decode count, the TCI link, the logger link with the
number of QSOs logged, and PSK Reporter when it is on.

## Contest mode

For contests that are worked with the standard FT8/FT4 messages, where the
exchange is the grid and the report — the
[FT Challenge](https://www.rttycontesting.com/ft-challenge/) is the model. The
**Normal / Contest** switch in the header turns it on; what it changes:

- **CQ with a tag**: `CQ FTC OK1BR JO60`. The tag is up to four letters
  (Preferences › Station › Contest); empty gives a plain CQ.
- **The contest's frequencies**: the band switcher and FT8 ↔ FT4 go to the
  contest frequency of the band (Preferences › Frequencies; the defaults are
  the FT Challenge's recommended sub-bands), and switching contest mode on or
  off retunes the radio there or back.
- **Every QSO starts with the grid** (Tx1), whatever *Skip Tx1* says — the
  grid is the exchange.
- **No 73 after RR73**: the other station's RR73 to your R-report completes
  the QSO — it is logged and TX switches off without a third acknowledgement.
  If the station sends RR73 again — some programs wait for a 73 — one 73 goes
  out.
- **My report before RR73**: when the other station rogers before your report
  has gone out (`R-12` straight after your call, or `R KN10` from a station
  that sends its grid again instead of a report), FTX answers with your
  R-report first, so that a report has gone out before the QSO is logged;
  RR73 follows if the station repeats itself.

The last two are switches in Preferences › Station › Contest. The contest log
itself — the exchange, points, multipliers and the Cabrillo file — is the
logbook's job (`log-for-linux` has an FT Challenge preset).

In either mode FTX remembers the grid each station sent during the session
and uses it when you answer a message that carries none.

## Logging and worked-before

FTX speaks the **WSJT-X UDP protocol** (schema 3) to `127.0.0.1:2237` by
default — the port `log-for-linux` listens on: a heartbeat, the status,
every decode, and the finished QSO as *QSO Logged* plus *Logged ADIF*.

- The QSO is logged when your 73 or RR73 has gone out (*Log the QSO
  automatically*, on by default); *Log QSO* on the console logs by hand at
  any time.
- The logged frequency is the dial plus the Tx audio offset, the power is
  what the radio reports.
- `log-for-linux` answers every decode with its verdict, which becomes the
  *B4* and *new DXCC* marks — both per band **and** mode.

Nothing here is required: without a logger the program works the same and the
marks stay empty. Another logger that listens to WSJT-X's UDP messages should
take the QSOs as well; only `log-for-linux` has been tried.

A WSJT-X compatible **ALL.TXT** of every decode and transmission can be
written too (Preferences › Logging, off by default).

## PSK Reporter

Off by default. With *Spot to PSK Reporter* on (Preferences › Logging), the
stations you decode are reported to
[pskreporter.info](https://pskreporter.info) the way WSJT-X reports them:
every two minutes, a station at most once in five minutes, and only stations
that sent a grid or a CQ. Each report carries your callsign and grid, the
program version, the antenna text you entered and the name of the radio as
the TCI server gives it. Spotting needs a callsign and a grid in
Preferences › Station and runs only while the radio is connected.

## Preferences

Everything is stored in `~/.config/ftx-for-linux/config.ini`.

- **Station** — callsign and grid; *Skip Tx1*, *RR73 instead of RRR*,
  *Double-click enables TX*; the limits for unanswered CQs and calls and the
  watchdog; the contest tag and the two contest rules.
- **Radio** — the TCI address, *Connect at start*, the TX audio level and the
  mode check before keying.
- **Frequencies** — the working frequency of every band for FT8 and FT4, and
  the contest frequencies. An empty row means the mode has no frequency on
  that band.
- **Decoder** — depth, a-priori decoding, the lower and upper edge of the
  decoded range (200–4000 Hz by default), and the clock warning threshold.
- **Logging** — ALL.TXT, the logger's host and port, automatic logging,
  PSK Reporter.
- **Display** — waterfall palette (the family's: Classic, Mono white, Mono
  green, Mono amber, Inferno, Turbo), rows per second, the opacity of the
  Rx/Tx markers, labels on the waterfall; list order (*Newest period first*),
  *Follow new decodes*, CQ highlight, the new-DXCC tag, the country column
  (off, CQ calls, all messages) and how many periods the Band activity list
  keeps.

## Command-line tools

The three tools are installed beside the application and use the same
decoders.

`ftx-decode` decodes WAV files (12000 S/s, 16-bit mono; 15 s for FT8, 7.5 s
for FT4) and prints the lines in the format of WSJT-X's `jt9`:

```sh
$ ftx-decode -d 3 210703_133430.wav
133430  16  0.3 2571 ~  W1FC F5BZB -08
```

`-5` selects FT4, `-d 1..3` the depth, `-c MYCALL -x HISCALL` enable
a-priori decoding.

`ftx-rx` decodes live from a TCI server: the decodes on stdout in the same
format, one status line per period on stderr. `ftx-record` saves UTC-aligned
periods as WSJT-X-style `YYMMDD_HHMMSS.wav` files:

```sh
ftx-rx -c OK1BR                      # the radio on this machine
ftx-record -n 10 ~/ft8-recordings    # ten FT8 periods
```

Both take `-H` with a TCI address (`host`, `ws://host:port` or `unix:/path`)
and `-5` for FT4; `--help` lists the rest.

## Files

| Path | What |
| --- | --- |
| `~/.config/ftx-for-linux/config.ini` | All settings |
| `~/.local/share/ftx-for-linux/ALL.TXT` | The WSJT-X style log of decodes and transmissions, when switched on |
| `cty.dat` | Country file, installed with the program. A copy in `~/.local/share/ftx-for-linux/` or `~/.local/share/log-for-linux/` takes precedence, so one refreshed file serves both programs |

## Environment variables

Everything that matters day to day is in Preferences. These are the few
switches that are not:

| Variable | Effect |
| --- | --- |
| `FTX_RX_TIMING=1` | Print the time each decoding stage took, and how each period ended |
| `FTX_TCI_DEBUG=1` | Log the WebSocket events of the TCI connection |
| `FTX_PSKREPORTER=host:port` | Send the reception reports to a collector of your own instead of pskreporter.info (testing) |

## Known limitations

- The waterfall shows the decoded range only — its upper end is the decoder's
  upper edge ([#5](https://github.com/OK1BR/ftx-for-linux/issues/5)).
- When the station you call answers someone else, FTX keeps calling until the
  limit stops it ([#8](https://github.com/OK1BR/ftx-for-linux/issues/8)).
- In a narrow window the status bar and the console's state line shorten
  their texts.
- The worked-before and new-DXCC marks need `log-for-linux`; the country
  comes from `cty.dat` and works without it.

## Reporting a bug

Open an [issue](https://github.com/OK1BR/ftx-for-linux/issues) and paste the
debug info from the app: **menu → About FTX for Linux → Troubleshooting →
Debugging Information → Copy Text**. It carries the program version, the GTK,
libadwaita and FFTW versions in use, the TCI address and the radio it reached,
the mode and the decoder settings, the state of contest mode and PSK Reporter,
and the paths of the config file and `cty.dat` — most of what a diagnosis
needs. For a wrong or missing decode, a recording of the period helps most:
`ftx-record` writes one, and `ftx-decode` shows what the decoder makes of it.

## Questions and conversation

Setup and operating questions, ideas you'd like to talk through before they
become a feature request, and your station or contest results go to
[Discussions](https://github.com/OK1BR/ftx-for-linux/discussions) — **Q&A**,
**Ideas** and **Show and tell**. Issues stay for concrete bugs and requests;
pull requests are not accepted, and [CONTRIBUTING.md](CONTRIBUTING.md) says
why.

## Design

- **WSJT-X is the source of truth.** The decoders are not a new design and
  not built on a reduced FT8 library: they are WSJT-X 3.0.2's Fortran, ported
  to C by hand, routine by routine. [docs/PORT-MAP.md](docs/PORT-MAP.md) lists
  which C file comes from which WSJT-X file.
- **Checked against the original.** Every stage — the 77-bit message codec,
  CRC, the LDPC decoder with OSD, synchronisation, demodulation, subtraction,
  the a-priori passes, the transmitted waveform — is compared with the output
  of the Fortran itself, bit for bit, and whole recordings must give the same
  decode lines. The gates, their vector generators (which link the WSJT-X
  Fortran) and the vectors are not part of this repository.
- **The decoder core is a library of its own**: `src/ftx/`, C99 and FFTW
  only, no GLib, all state in explicit context structures — several decoders
  can run in one process. Above it sits a GLib layer without GTK
  (`src/app/`: TCI client, period assembly, the RX and TX engines, the
  message logic, UDP and PSK Reporter clients) and the GTK4/libadwaita window
  (`src/ui/`).
- **The operating logic is WSJT-X's too.** The standard messages, the
  auto-sequencer and the logging rules follow `mainwindow.cpp`; where FTX
  deliberately does something else — the contest rules above, the `?`
  decodes, the limits on unanswered calls — it is a setting or it is said
  here.
- **TCI only.** The radio in this family is a TCI server, and one connection
  that carries audio, keying and frequency replaces the usual chain of
  virtual audio devices and rig control.

The window was laid out as mockups first; they and the reasons behind the
layout are in [docs/mockups/](docs/mockups/README.md).

## Credits

The decoder core is a C port of the FT8/FT4 code in
[WSJT-X](https://github.com/WSJTX/wsjtx) **v3.0.2** (git `ccdfaf3`),
Copyright (C) 2001-2026 by Joe Taylor, K1JT, Bill Somerville, G4WJS,
Steve Franke, K9AN, Nico Palermo, IV3NWV, Uwe Risse, DG2YCB, Brian Moran,
N9ADG, Roger Rehr, W3SZ, John Nelson, G4KLA, Charlie Suckling, DL3WDG, and
Terrell Deppe, KJ5HST. Every ported file names its WSJT-X source file in its
header.

The country of a station comes from Jim Reisert AD1C's Amateur Radio Country
Files (`data/cty.dat`, MIT, see `data/cty.dat.LICENSE`).

## License

GPL-3.0-or-later, as WSJT-X; see [LICENSE](LICENSE). © Richard Fakenberg,
OK1BR, for the port and the application.

## Author

Richard Fakenberg — **OK1BR** — [rifak.cz](https://rifak.cz)
