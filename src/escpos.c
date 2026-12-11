#include "escpos.h"

#include <math.h>
#include <string.h>

#define DLE 0x10
#define ESC 0x1b
#define FS 0x1c
#define GS 0x1d
#define MAX_FEED_PER_COMMAND 255
#define THRESHOLD 128

static int write_bytes(FILE *out, const unsigned char *buf, size_t len)
{
  return fwrite(buf, 1, len, out) == len ? 0 : -1;
}

void xp_unpack_bits_row(const unsigned char *bits, size_t width,
                        unsigned char *gray)
{
  for (size_t x = 0; x < width; x++) {
    int black = bits[x / 8] & (0x80 >> (x % 8));
    gray[x] = black ? 0 : XP_WHITE;
  }
}

static void pad_row(const unsigned char *src, size_t src_width,
                    unsigned char *dst)
{
  memset(dst, XP_WHITE, XP_HEAD_DOTS);
  memcpy(dst + (XP_HEAD_DOTS - src_width) / 2, src, src_width);
}

/*
 * Area-average shrink of one row. Both rows are laid on a common grid where a
 * source pixel is XP_HEAD_DOTS units wide and an output pixel is src_width
 * units wide, so every overlap is a whole number.
 */
static void shrink_row(const unsigned char *src, size_t src_width,
                       unsigned char *dst)
{
  for (size_t x = 0; x < XP_HEAD_DOTS; x++) {
    size_t pos = x * src_width;
    size_t end = pos + src_width;
    size_t sum = 0;

    while (pos < end) {
      size_t i = pos / XP_HEAD_DOTS;
      size_t pixel_end = (i + 1) * XP_HEAD_DOTS;
      size_t overlap = (pixel_end < end ? pixel_end : end) - pos;

      sum += src[i] * overlap;
      pos += overlap;
    }
    dst[x] = (unsigned char)((sum + src_width / 2) / src_width);
  }
}

static void emit_scaled_row(xp_scaler_t *s, unsigned char *dst)
{
  for (int x = 0; x < XP_HEAD_DOTS; x++)
    dst[x] = (unsigned char)((s->sum[x] + s->src_width / 2) / s->src_width);
  memset(s->sum, 0, sizeof(s->sum));
  s->rows_filled = 0;
}

static void accumulate(xp_scaler_t *s, const unsigned char *row, size_t weight)
{
  for (int x = 0; x < XP_HEAD_DOTS; x++)
    s->sum[x] += (unsigned)(row[x] * weight);
  s->rows_filled += weight;
}

void xp_scaler_init(xp_scaler_t *s, size_t src_width)
{
  memset(s, 0, sizeof(*s));
  s->src_width = src_width;
}

int xp_scaler_add_row(xp_scaler_t *s, const unsigned char *src,
                      unsigned char *dst)
{
  unsigned char row[XP_HEAD_DOTS];
  size_t weight = XP_HEAD_DOTS; /* one source row, on the common grid */
  size_t room = s->src_width - s->rows_filled;

  if (s->src_width <= XP_HEAD_DOTS) {
    pad_row(src, s->src_width, dst);
    return 1;
  }
  shrink_row(src, s->src_width, row);
  if (weight < room) {
    accumulate(s, row, weight);
    return 0;
  }
  accumulate(s, row, room);
  emit_scaled_row(s, dst);
  accumulate(s, row, weight - room);
  return 1;
}

int xp_scaler_finish(xp_scaler_t *s, unsigned char *dst)
{
  unsigned char white[XP_HEAD_DOTS];

  if (s->rows_filled == 0)
    return 0;
  memset(white, XP_WHITE, sizeof(white));
  accumulate(s, white, s->src_width - s->rows_filled);
  emit_scaled_row(s, dst);
  return 1;
}

void xp_build_tone_lut(unsigned char lut[256], double gamma)
{
  for (int i = 0; i < 256; i++)
    lut[i] = i >= XP_WHITE_CLIP
                 ? XP_WHITE
                 : (unsigned char)lround(255.0 * pow(i / 255.0, gamma));
}

void xp_dither_init(xp_dither_t *d, xp_dither_mode_t mode)
{
  memset(d, 0, sizeof(*d));
  d->mode = mode;
}

static void set_black(unsigned char *bits, int x)
{
  bits[x / 8] |= (unsigned char)(0x80 >> (x % 8));
}

/* Floyd-Steinberg; errors are kept multiplied by 16. Pixel x is slot x + 1. */
static void diffuse_row(xp_dither_t *d, const unsigned char *gray,
                        unsigned char *bits)
{
  for (int x = 0; x < XP_HEAD_DOTS; x++) {
    int value = gray[x] * 16 + d->err_cur[x + 1];
    int black = value < THRESHOLD * 16;
    int error = value - (black ? 0 : XP_WHITE * 16);

    if (black)
      set_black(bits, x);
    d->err_cur[x + 2] += error * 7 / 16;
    d->err_next[x] += error * 3 / 16;
    d->err_next[x + 1] += error * 5 / 16;
    d->err_next[x + 2] += error / 16;
  }
  memcpy(d->err_cur, d->err_next, sizeof(d->err_cur));
  memset(d->err_next, 0, sizeof(d->err_next));
}

void xp_dither_row(xp_dither_t *d, const unsigned char *gray,
                   unsigned char *bits)
{
  memset(bits, 0, XP_HEAD_BYTES);
  if (d->mode == XP_DITHER_DIFFUSION) {
    diffuse_row(d, gray, bits);
    return;
  }
  for (int x = 0; x < XP_HEAD_DOTS; x++)
    if (gray[x] < THRESHOLD)
      set_black(bits, x);
}

static int row_is_blank(const unsigned char *row)
{
  for (int i = 0; i < XP_HEAD_BYTES; i++)
    if (row[i])
      return 0;
  return 1;
}

static int is_realtime_command(unsigned char byte)
{
  return byte == 0x04 || byte == 0x05 || byte == 0x14; /* EOT, ENQ, DC4 */
}

void xp_escape_realtime(unsigned char *data, size_t len)
{
  for (size_t i = 0; i + 1 < len; i++)
    if (data[i] == DLE && is_realtime_command(data[i + 1]))
      data[i] = 0;
}

/* GS v 0: print a raster bit image of `rows` rows, XP_HEAD_BYTES wide. */
static int write_raster(FILE *out, const unsigned char *data, int rows)
{
  unsigned char header[8] = {GS, 'v', '0', 0, XP_HEAD_BYTES, 0,
                             (unsigned char)rows, 0};

  if (write_bytes(out, header, sizeof(header)))
    return -1;
  return write_bytes(out, data, (size_t)rows * XP_HEAD_BYTES);
}

static int flush_band(xp_page_t *p)
{
  int rows = p->band_rows;
  int trailing_blank = 0;

  while (rows > 0 && row_is_blank(p->band + (rows - 1) * XP_HEAD_BYTES)) {
    rows--;
    trailing_blank++;
  }
  p->band_rows = 0;
  if (rows == 0) {
    p->pending_blank_rows += trailing_blank;
    return 0;
  }
  if (xp_cmd_feed_dots(p->out, p->pending_blank_rows))
    return -1;
  p->pending_blank_rows = trailing_blank;
  xp_escape_realtime(p->band, (size_t)rows * XP_HEAD_BYTES);
  return write_raster(p->out, p->band, rows);
}

void xp_page_begin(xp_page_t *p, FILE *out, int trim_trailing_blank)
{
  memset(p, 0, sizeof(*p));
  p->out = out;
  p->trim_trailing_blank = trim_trailing_blank;
}

int xp_page_add_row(xp_page_t *p, const unsigned char *bits)
{
  memcpy(p->band + p->band_rows * XP_HEAD_BYTES, bits, XP_HEAD_BYTES);
  p->band_rows++;
  if (p->band_rows < XP_BAND_ROWS)
    return 0;
  return flush_band(p);
}

int xp_page_end(xp_page_t *p)
{
  int blank;

  if (flush_band(p))
    return -1;
  blank = p->pending_blank_rows;
  p->pending_blank_rows = 0;
  if (p->trim_trailing_blank)
    return 0;
  return xp_cmd_feed_dots(p->out, blank);
}

int xp_cmd_wake(FILE *out)
{
  static const unsigned char padding[XP_WAKE_PADDING];
  return write_bytes(out, padding, sizeof(padding));
}

/* ESC @ resets the printer; FS . leaves Chinese double-byte mode, so if the
   printer ever misreads image data as text it cannot swallow the next command. */
int xp_cmd_init(FILE *out)
{
  const unsigned char cmd[] = {ESC, '@', FS, '.'};
  return write_bytes(out, cmd, sizeof(cmd));
}

/* ESC J n: feed n dots; split because n is a single byte. */
int xp_cmd_feed_dots(FILE *out, int dots)
{
  while (dots > 0) {
    int step = dots > MAX_FEED_PER_COMMAND ? MAX_FEED_PER_COMMAND : dots;
    const unsigned char cmd[] = {ESC, 'J', (unsigned char)step};

    if (write_bytes(out, cmd, sizeof(cmd)))
      return -1;
    dots -= step;
  }
  return 0;
}

int xp_cmd_cut(FILE *out)
{
  const unsigned char cmd[] = {GS, 'V', 1};
  return write_bytes(out, cmd, sizeof(cmd));
}

int xp_cmd_drawer(FILE *out, int pin)
{
  const unsigned char cmd[] = {ESC, 'p', (unsigned char)(pin ? 1 : 0), 0x40,
                               0x50};
  return write_bytes(out, cmd, sizeof(cmd));
}

int xp_cmd_beep(FILE *out)
{
  const unsigned char cmd[] = {ESC, 'B', 4, 1};
  return write_bytes(out, cmd, sizeof(cmd));
}
