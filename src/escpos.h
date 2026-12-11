/*
 * ESC/POS output for 58 mm thermal printers (384-dot head, 203 dpi).
 * No CUPS dependency, so it can be unit-tested on its own.
 *
 * Every function that writes returns 0 on success and -1 on a write error.
 */
#ifndef XP_ESCPOS_H
#define XP_ESCPOS_H

#include <stddef.h>
#include <stdio.h>

#define XP_HEAD_DOTS 384
#define XP_HEAD_BYTES (XP_HEAD_DOTS / 8)
#define XP_BAND_ROWS 24
#define XP_DOTS_PER_MM 8
#define XP_WHITE 255
/* Input gray at or above this prints as white (page backgrounds, paper tint). */
#define XP_WHITE_CLIP 235
/*
 * NUL bytes sent before ESC @ at job start. A printer waking from idle (or
 * resetting) can drop the first USB packet(s); losing NULs is harmless, while
 * losing a GS v 0 header makes the image print as text. Also long enough to
 * complete a raster band left unfinished by an aborted job.
 */
#define XP_WAKE_PADDING (XP_BAND_ROWS * XP_HEAD_BYTES)

typedef enum { XP_DITHER_DIFFUSION, XP_DITHER_THRESHOLD } xp_dither_mode_t;

typedef struct {
  xp_dither_mode_t mode;
  int err_cur[XP_HEAD_DOTS + 2];
  int err_next[XP_HEAD_DOTS + 2];
} xp_dither_t;

typedef struct {
  FILE *out;
  int trim_trailing_blank;
  unsigned char band[XP_BAND_ROWS * XP_HEAD_BYTES];
  int band_rows;
  int pending_blank_rows;
} xp_page_t;

typedef struct {
  size_t src_width;
  size_t rows_filled; /* vertical fill of the output row, in 1/src_width */
  unsigned sum[XP_HEAD_DOTS];
} xp_scaler_t;

/* 1-bit row (1 = black, MSB first) to gray (0 = black, 255 = white). */
void xp_unpack_bits_row(const unsigned char *bits, size_t width,
                        unsigned char *gray);

/*
 * Fits gray rows of any width to XP_HEAD_DOTS. Narrower rows are centred on
 * white; wider rows are shrunk (area average, aspect ratio kept), so several
 * source rows make one output row.
 */
void xp_scaler_init(xp_scaler_t *s, size_t src_width);

/* Feeds one source row. Returns 1 if `dst` now holds an output row, else 0. */
int xp_scaler_add_row(xp_scaler_t *s, const unsigned char *src,
                      unsigned char *dst);

/* Call after the last row. Returns 1 if `dst` holds a final partial row. */
int xp_scaler_finish(xp_scaler_t *s, unsigned char *dst);

/*
 * Tone curve that keeps pure black and pure white; gamma > 1 prints darker.
 * Values >= XP_WHITE_CLIP become white so a light page background is not
 * dithered into a field of stray dots.
 */
void xp_build_tone_lut(unsigned char lut[256], double gamma);

void xp_dither_init(xp_dither_t *d, xp_dither_mode_t mode);

/* XP_HEAD_DOTS gray pixels to XP_HEAD_BYTES packed bits (1 = black). */
void xp_dither_row(xp_dither_t *d, const unsigned char *gray,
                   unsigned char *bits);

/*
 * Clears every DLE (0x10) byte that is followed by 0x04, 0x05 or 0x14. Printers
 * execute DLE EOT, DLE ENQ and DLE DC4 as real-time commands even inside image
 * data, and some of them (DLE ENQ 2, DLE DC4 8) flush the receive buffer, which
 * makes the rest of the image print as text. Costs one dot per match.
 */
void xp_escape_realtime(unsigned char *data, size_t len);

void xp_page_begin(xp_page_t *p, FILE *out, int trim_trailing_blank);
int xp_page_add_row(xp_page_t *p, const unsigned char *bits);
int xp_page_end(xp_page_t *p);

int xp_cmd_wake(FILE *out); /* XP_WAKE_PADDING NUL bytes */
int xp_cmd_init(FILE *out);
int xp_cmd_feed_dots(FILE *out, int dots);
int xp_cmd_cut(FILE *out);
int xp_cmd_drawer(FILE *out, int pin); /* pin 0 or 1 */
int xp_cmd_beep(FILE *out);

#endif
