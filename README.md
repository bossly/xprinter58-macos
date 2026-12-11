# Xprinter 58 driver for macOS

CUPS driver for 58 mm ESC/POS thermal receipt printers that show up on USB as
**Printer-58** (Xprinter XP-58, POS-58, ZJ-58 and similar; USB 0483:070b).
Built and checked on macOS 27 (Apple silicon); the binary is universal
(arm64 + x86_64) and targets macOS 11 or later.

It is a PPD plus one small raster filter. No kernel or system extension.

## Install

Needs the Xcode Command Line Tools (`xcode-select --install`).

```bash
make
```

```bash
sudo ./install.sh
```

The installer copies the filter to `/Library/Printers/Xprinter/Filters/`, the
PPD to `/Library/Printers/PPDs/Contents/Resources/`, finds the printer on USB
and creates the queue **Xprinter_58**. If the printer is not plugged in, it
installs the driver only; run it again once the printer is connected.

Test:

```bash
echo "Hello from Xprinter 58" | lp -d Xprinter_58
```

or print from any app and pick one of the driver's paper sizes (see below).

`make pkg` builds an unsigned installer package in `build/` that does the same
thing. `sudo ./uninstall.sh` removes everything.

## Options

| Option | Default | Notes |
|---|---|---|
| Media Size | 48mm actual size x 210mm | See *Paper sizes* below. Custom sizes are allowed. |
| Dithering | Error diffusion | Use *Threshold* for the crispest small text. |
| Darkness | Normal | Light / Normal / Dark tone curve. |
| Blank space at end of page | Do not print | Receipt ends where the content ends. |
| Feed after print | 12 mm | Enough to clear the tear bar. |
| Cutting | No cutting | For models with a cutter. |
| Cash Drawer | Do not open | Drawer 1 / 2, before or after printing. |
| Beeper | No beep | |

Per job: `lp -d Xprinter_58 -o Dithering=Threshold -o FeedDist=Feed24mm file.pdf`

## Paper sizes

The head prints 48 mm (384 dots) across. Pick the size that matches how the
document was laid out:

| Size | Use it for | Result |
|---|---|---|
| 48 mm (shown as *48 x … mm*) | Documents made for this printer | Actual size, sharpest |
| 58 mm (*58 x … mm*) | Receipts laid out for the full 58 mm roll | Shrunk to 83 % |
| 80 mm (*80 x … mm*) | Receipts laid out for 80 mm printers, most web receipts | Shrunk to 60 % |

Any page wider than 48 mm is shrunk to fit, keeping its proportions; nothing
is cut off. If a web receipt is cut off on the right in the browser's print
preview, the page is too narrow for it: choose the next wider size.

Small text on a shrunk page is usually crisper with *Dithering: Threshold*.

## Development

```bash
make test
```

runs the unit tests and `cupstestppd`.

```bash
make e2e
```

runs a receipt through the real CUPS raster chain and the filter, then decodes
the ESC/POS output back into `out.pbm` so it can be inspected without paper.

## Troubleshooting

- **Moved to another USB port and it stopped printing**: the printer reports
  no usable serial number, so its address contains the port location. Run
  `sudo ./install.sh` again.
- **Job stops with a filter error**: `cupsctl --debug-logging`, print again,
  then read `/var/log/cups/error_log`. Turn it off with
  `cupsctl --no-debug-logging`.
- **Cut off on the right in the print preview**: the content is wider than
  the chosen page. Choose the 58 mm or 80 mm size (see *Paper sizes*).

## Limits

- The `.pkg` is not signed or notarized, so Gatekeeper warns on other Macs.
- Apple has deprecated PPD-based printer drivers. They work on macOS 27.0;
  a later release may drop them.

MIT licensed. Option set based on the POS-58 PPD from
[IntegersOfK/Hoin-POS-58-80](https://github.com/IntegersOfK/Hoin-POS-58-80);
the filter is a new implementation.
