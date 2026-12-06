# Contributing

Thanks for your interest — but please read this before opening anything.

## Pull requests are not accepted

This project does **not** accept pull requests. The decoders are a hand port
of WSJT-X's FT8 and FT4 code and are held to the original bit for bit: every
change is run against the output of the WSJT-X Fortran itself before it
ships, and anything that touches operating — the sequencer, the transmitter,
logging — is checked on the air before its issue is closed. A patch that
looks correct in isolation can quietly lose decodes, or put something on the
air that should not be there. Unsolicited PRs will be closed without review,
regardless of quality.

## What IS welcome: issues

- **Missed or wrong decodes** — the single most useful report. A recording
  of the period (`ftx-record` writes one, WSJT-X's `.wav` files work as well)
  together with what WSJT-X decoded from it shows at once whether the port
  and the original disagree.
- **Bug reports** — with your distro, the `ftx-for-linux` version, the TCI
  server you connect to and steps to reproduce. The debug info from
  *About → Troubleshooting → Debugging Information* carries most of it.
- **Other TCI servers** — the program has only been run against
  `sdr-for-linux`. A report from another TCI radio, working or not, is
  valuable.
- **Feature requests** — especially from real operating experience
  (contesting, DXing, digimodes).

## Questions and conversation: Discussions

Not everything is a bug report. For the rest, use
[Discussions](https://github.com/OK1BR/ftx-for-linux/discussions):

- **Q&A** — setup and operating questions: connecting to your TCI server,
  the clock, logging, contest mode, "is this expected?". Not sure whether
  something is a bug? Start here. An answered question stays findable for the
  next operator with the same problem.
- **Ideas** — something you'd like to talk through before it becomes a
  concrete feature request.
- **Show and tell** — your station, your screenshots, the contest you worked
  with it.

Issues stay for concrete bugs and requests.

## Why so strict?

WSJT-X is the source of truth here: the decoders are its code in another
language, not a design of their own, and each stage is compared with the
original's output bit for bit. A change that makes the port differ from
WSJT-X is a bug even when it decodes more. That discipline is incompatible
with drive-by code contributions — but it is why the decodes can be trusted
to be WSJT-X's. Reports, recordings and on-air testing are where outside
help genuinely moves this project forward.

73 de OK1BR
