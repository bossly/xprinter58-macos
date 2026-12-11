#!/bin/sh
# Installs the Xprinter 58 driver and creates the print queue.
# Usage: make && sudo ./install.sh
set -eu

cd "$(dirname "$0")"

FILTER_SRC=build/rastertoxp58
FILTER_DIR=/Library/Printers/Xprinter/Filters
PPD_DIR=/Library/Printers/PPDs/Contents/Resources

if [ "$(id -u)" != 0 ]; then
  echo "install.sh must run as root: sudo ./install.sh" >&2
  exit 1
fi
if [ ! -x "$FILTER_SRC" ]; then
  echo "$FILTER_SRC not found. Run 'make' (without sudo) first." >&2
  exit 1
fi

# CUPS refuses filters that are not root-owned or are group/world-writable.
install -d -o root -g wheel -m 755 /Library/Printers/Xprinter "$FILTER_DIR"
install -o root -g wheel -m 755 "$FILTER_SRC" "$FILTER_DIR/rastertoxp58"

install -d -o root -g admin -m 755 "$PPD_DIR"
gzip -c ppd/xprinter58.ppd > "$PPD_DIR/Xprinter 58.gz"
chown root:wheel "$PPD_DIR/Xprinter 58.gz"
chmod 644 "$PPD_DIR/Xprinter 58.gz"

echo "Installed filter and PPD."
sh scripts/postinstall
