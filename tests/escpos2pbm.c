/*
 * escpos2pbm - turn the filter's ESC/POS output back into a PBM image, so the
 * result can be looked at without a printer.
 *
 * Usage: escpos2pbm < out.bin > out.pbm
 * Understands only the commands rastertoxp58 emits; anything else is an error.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIDTH_BYTES 48

static unsigned char *rows;
static size_t row_count, row_capacity;

static void fail(const char *message, long offset)
{
  fprintf(stderr, "escpos2pbm: %s at byte %ld\n", message, offset);
  exit(1);
}

static unsigned char *append_rows(size_t count)
{
  if (row_count + count > row_capacity) {
    row_capacity = (row_count + count) * 2;
    rows = realloc(rows, row_capacity * WIDTH_BYTES);
    if (!rows)
      fail("out of memory", ftell(stdin));
  }
  memset(rows + row_count * WIDTH_BYTES, 0, count * WIDTH_BYTES);
  row_count += count;
  return rows + (row_count - count) * WIDTH_BYTES;
}

static int need_byte(void)
{
  int c = getchar();

  if (c == EOF)
    fail("truncated command", ftell(stdin));
  return c;
}

static void skip(int count)
{
  while (count-- > 0)
    need_byte();
}

static void read_raster(void)
{
  int mode = need_byte();
  int width = need_byte() | need_byte() << 8;
  int height = need_byte() | need_byte() << 8;
  unsigned char *dst;

  if (mode != 0 || width != WIDTH_BYTES)
    fail("unexpected GS v 0 mode or width", ftell(stdin));
  dst = append_rows((size_t)height);
  if (fread(dst, WIDTH_BYTES, (size_t)height, stdin) != (size_t)height)
    fail("truncated raster data", ftell(stdin));
}

static void read_esc(void)
{
  switch (need_byte()) {
  case '@':
    break;
  case 'J':
    append_rows((size_t)need_byte());
    break;
  case 'p':
    skip(3);
    break;
  case 'B':
    skip(2);
    break;
  default:
    fail("unknown ESC command", ftell(stdin) - 1);
  }
}

static void read_gs(void)
{
  int command = need_byte();

  if (command == 'V')
    skip(1);
  else if (command == 'v' && need_byte() == '0')
    read_raster();
  else
    fail("unknown GS command", ftell(stdin) - 1);
}

int main(void)
{
  int c;

  while ((c = getchar()) != EOF) {
    if (c == 0x00)
      ; /* NUL wake-up padding */
    else if (c == 0x1b)
      read_esc();
    else if (c == 0x1d)
      read_gs();
    else if (c == 0x1c && need_byte() == '.')
      ; /* FS .: cancel Chinese mode */
    else
      fail("unexpected byte outside a command", ftell(stdin) - 1);
  }
  printf("P4\n%d %zu\n", WIDTH_BYTES * 8, row_count);
  fwrite(rows, WIDTH_BYTES, row_count, stdout);
  return 0;
}
