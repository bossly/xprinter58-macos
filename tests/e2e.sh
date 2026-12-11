#!/bin/sh
# Offline end-to-end check: text -> PDF -> CUPS raster -> rastertoxp58 ->
# decoded PBM. Needs no printer and no installed driver.
# Usage: tests/e2e.sh [output-dir]   (run from the project root after `make`)
set -eu

OUT=${1:-$(mktemp -d)}
PPD_FILE=ppd/xprinter58.ppd
mkdir -p "$OUT"

printf 'XPRINTER 58 TEST\n================\nCoffee        2.50\nBagel         3.20\n----------------\nTOTAL         5.70\n\nThank you!\n' > "$OUT/receipt.txt"

cupsfilter -p "$PPD_FILE" -i text/plain -m application/pdf -o cpi=14 -o lpi=7 \
  "$OUT/receipt.txt" > "$OUT/receipt.pdf" 2> "$OUT/pdf.log"
cupsfilter -p "$PPD_FILE" -i application/pdf -m application/vnd.cups-raster \
  "$OUT/receipt.pdf" > "$OUT/page.ras" 2> "$OUT/raster.log"
PPD=$PPD_FILE build/rastertoxp58 1 user title 1 "" "$OUT/page.ras" \
  > "$OUT/out.bin" 2> "$OUT/filter.log"
build/escpos2pbm < "$OUT/out.bin" > "$OUT/out.pbm"

SIZE=$(sed -n 2p "$OUT/out.pbm")
WIDTH=${SIZE% *}
HEIGHT=${SIZE#* }
if [ "$WIDTH" != 384 ]; then
  echo "FAIL: decoded width is $WIDTH, expected 384" >&2
  exit 1
fi
# The 210 mm page is 1678 rows; trimming must leave far less than that.
if [ "$HEIGHT" -lt 100 ] || [ "$HEIGHT" -gt 800 ]; then
  echo "FAIL: decoded height is $HEIGHT, expected a trimmed receipt" >&2
  exit 1
fi
echo "PASS: ${WIDTH}x${HEIGHT} image at $OUT/out.pbm"

# An 80 mm page (640 dots) must be shrunk to the 384-dot head, not cropped.
WIDE="-o PageSize=X80mmY210mm"
# shellcheck disable=SC2086
cupsfilter -p "$PPD_FILE" $WIDE -i text/plain -m application/pdf -o cpi=14 \
  -o lpi=7 "$OUT/receipt.txt" > "$OUT/wide.pdf" 2> "$OUT/wide-pdf.log"
# shellcheck disable=SC2086
cupsfilter -p "$PPD_FILE" $WIDE -i application/pdf \
  -m application/vnd.cups-raster "$OUT/wide.pdf" > "$OUT/wide.ras" \
  2> "$OUT/wide-raster.log"
PPD=$PPD_FILE build/rastertoxp58 1 user title 1 "" "$OUT/wide.ras" \
  > "$OUT/wide.bin" 2> "$OUT/wide-filter.log"
build/escpos2pbm < "$OUT/wide.bin" > "$OUT/wide.pbm"

WIDE_SIZE=$(sed -n 2p "$OUT/wide.pbm")
WIDE_HEIGHT=${WIDE_SIZE#* }
# Same text shrunk to 60 %: clearly shorter than the actual-size run.
if [ "${WIDE_SIZE% *}" != 384 ] || [ "$WIDE_HEIGHT" -lt 60 ] ||
   [ "$WIDE_HEIGHT" -ge "$HEIGHT" ]; then
  echo "FAIL: 80 mm page decoded to $WIDE_SIZE, expected 384 wide and shorter than $HEIGHT" >&2
  exit 1
fi
echo "PASS: 80 mm page shrunk to ${WIDE_SIZE% *}x${WIDE_HEIGHT} at $OUT/wide.pbm"
