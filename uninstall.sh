#!/bin/sh
# Removes the Xprinter 58 print queue, filter and PPD.
# Usage: sudo ./uninstall.sh
set -eu

QUEUE=Xprinter_58

if [ "$(id -u)" != 0 ]; then
  echo "uninstall.sh must run as root: sudo ./uninstall.sh" >&2
  exit 1
fi

if lpstat -p "$QUEUE" >/dev/null 2>&1; then
  lpadmin -x "$QUEUE"
  echo "Removed print queue $QUEUE"
fi

rm -f /Library/Printers/Xprinter/Filters/rastertoxp58
rm -f "/Library/Printers/PPDs/Contents/Resources/Xprinter 58.gz"
rmdir /Library/Printers/Xprinter/Filters /Library/Printers/Xprinter 2>/dev/null || true
pkgutil --forget local.xprinter58.driver >/dev/null 2>&1 || true
echo "Xprinter 58 driver removed."
