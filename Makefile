CC       = clang
VERSION  = 1.1.2
ARCHS    = -arch arm64 -arch x86_64
MIN_OS   = -mmacosx-version-min=11.0
WARN     = -Wall -Wextra -Werror
CFLAGS   = -O2 -std=c11 $(WARN) $(MIN_OS)

FILTER   = build/rastertoxp58
PKG      = build/xprinter58-$(VERSION).pkg
PKGROOT  = build/pkgroot
FILTERDIR = Library/Printers/Xprinter/Filters
PPDDIR   = Library/Printers/PPDs/Contents/Resources

all: $(FILTER)

build:
	mkdir -p build

# The ppd* calls in libcups are marked deprecated but are still how a filter
# reads its options, so that one warning is silenced for the filter only.
$(FILTER): src/rastertoxp58.c src/escpos.c src/escpos.h | build
	$(CC) $(CFLAGS) $(ARCHS) -Wno-deprecated-declarations -o $@ \
		src/rastertoxp58.c src/escpos.c -lcups -lcupsimage
	codesign --force --sign - $@

build/test_escpos: tests/test_escpos.c src/escpos.c src/escpos.h | build
	$(CC) $(CFLAGS) -o $@ tests/test_escpos.c src/escpos.c

build/escpos2pbm: tests/escpos2pbm.c | build
	$(CC) $(CFLAGS) -o $@ tests/escpos2pbm.c

test: build/test_escpos
	./build/test_escpos
	cupstestppd -I filters -W translations -W sizes ppd/xprinter58.ppd

e2e: $(FILTER) build/escpos2pbm
	sh tests/e2e.sh build/e2e

pkg: $(FILTER)
	rm -rf $(PKGROOT)
	mkdir -p $(PKGROOT)/$(FILTERDIR) "$(PKGROOT)/$(PPDDIR)"
	cp $(FILTER) $(PKGROOT)/$(FILTERDIR)/
	gzip -c ppd/xprinter58.ppd > "$(PKGROOT)/$(PPDDIR)/Xprinter 58.gz"
	pkgbuild --root $(PKGROOT) --install-location / \
		--identifier local.xprinter58.driver --version $(VERSION) \
		--ownership recommended --scripts scripts $(PKG)

clean:
	rm -rf build

.PHONY: all test e2e pkg clean
