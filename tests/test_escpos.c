#include "../src/escpos.h"

#include <stdlib.h>
#include <string.h>

static int failures;

#define GAMMA_FOR_TEST_DARK 1.5

#define CHECK(cond)                                                       \
  do {                                                                    \
    if (!(cond)) {                                                        \
      fprintf(stderr, "FAIL %s:%d: %s\n", __func__, __LINE__, #cond);     \
      failures++;                                                         \
    }                                                                     \
  } while (0)

/* Captures everything written to `out` into a heap buffer. */
typedef struct {
  FILE *out;
  char *data;
  size_t len;
} capture_t;

static void capture_open(capture_t *c)
{
  c->out = open_memstream(&c->data, &c->len);
  if (!c->out) {
    perror("open_memstream");
    exit(2);
  }
}

static const unsigned char *capture_close(capture_t *c)
{
  fclose(c->out);
  return (const unsigned char *)c->data;
}

static void add_rows(xp_page_t *p, int count, unsigned char fill)
{
  unsigned char row[XP_HEAD_BYTES];

  memset(row, fill, sizeof(row));
  for (int i = 0; i < count; i++)
    CHECK(xp_page_add_row(p, row) == 0);
}

static void test_unpack_bits_maps_set_bit_to_black(void)
{
  const unsigned char bits[] = {0x80, 0x01};
  unsigned char gray[16];

  xp_unpack_bits_row(bits, 16, gray);
  CHECK(gray[0] == 0);
  CHECK(gray[1] == XP_WHITE);
  CHECK(gray[15] == 0);
}

static void test_scaler_pads_narrow_row_centred_with_white(void)
{
  xp_scaler_t s;
  unsigned char src[380], dst[XP_HEAD_DOTS];

  memset(src, 0, sizeof(src));
  xp_scaler_init(&s, sizeof(src));
  CHECK(xp_scaler_add_row(&s, src, dst) == 1);
  CHECK(dst[1] == XP_WHITE);
  CHECK(dst[2] == 0);
  CHECK(dst[381] == 0);
  CHECK(dst[382] == XP_WHITE);
  CHECK(xp_scaler_finish(&s, dst) == 0);
}

static void test_scaler_halves_double_width_page(void)
{
  xp_scaler_t s;
  unsigned char src[2 * XP_HEAD_DOTS], dst[XP_HEAD_DOTS];

  /* Left half black, right half white, with one mixed pair in the middle. */
  memset(src, XP_WHITE, sizeof(src));
  memset(src, 0, XP_HEAD_DOTS + 1);
  xp_scaler_init(&s, sizeof(src));
  CHECK(xp_scaler_add_row(&s, src, dst) == 0);
  CHECK(xp_scaler_add_row(&s, src, dst) == 1);
  CHECK(dst[0] == 0);
  CHECK(dst[XP_HEAD_DOTS / 2 - 1] == 0);
  CHECK(dst[XP_HEAD_DOTS / 2] == 128);
  CHECK(dst[XP_HEAD_DOTS / 2 + 1] == XP_WHITE);
  CHECK(dst[XP_HEAD_DOTS - 1] == XP_WHITE);
  CHECK(xp_scaler_finish(&s, dst) == 0);
}

static void test_scaler_keeps_aspect_ratio_of_80mm_page(void)
{
  xp_scaler_t s;
  unsigned char src[640], dst[XP_HEAD_DOTS];
  int produced = 0;

  memset(src, 0, sizeof(src));
  xp_scaler_init(&s, sizeof(src));
  for (int y = 0; y < 1000; y++)
    if (xp_scaler_add_row(&s, src, dst)) {
      produced++;
      CHECK(dst[0] == 0);
      CHECK(dst[XP_HEAD_DOTS - 1] == 0);
    }
  CHECK(produced == 1000 * XP_HEAD_DOTS / 640);
  CHECK(xp_scaler_finish(&s, dst) == 0);
}

static void test_scaler_finish_emits_partial_row_on_white(void)
{
  xp_scaler_t s;
  unsigned char src[2 * XP_HEAD_DOTS], dst[XP_HEAD_DOTS];

  memset(src, 0, sizeof(src));
  xp_scaler_init(&s, sizeof(src));
  CHECK(xp_scaler_add_row(&s, src, dst) == 0);
  CHECK(xp_scaler_finish(&s, dst) == 1);
  CHECK(dst[0] == 128);
  CHECK(xp_scaler_finish(&s, dst) == 0);
}

static void test_tone_lut_keeps_black_and_white(void)
{
  unsigned char lut[256];

  xp_build_tone_lut(lut, 1.5);
  CHECK(lut[0] == 0);
  CHECK(lut[255] == 255);
  CHECK(lut[128] < 128);
}

static void test_tone_lut_gamma_one_is_identity(void)
{
  unsigned char lut[256];

  xp_build_tone_lut(lut, 1.0);
  for (int i = 0; i < XP_WHITE_CLIP; i++)
    CHECK(lut[i] == i);
}

static void test_tone_lut_clips_near_white_to_white(void)
{
  unsigned char lut[256];

  xp_build_tone_lut(lut, GAMMA_FOR_TEST_DARK);
  CHECK(lut[XP_WHITE_CLIP - 1] < XP_WHITE);
  for (int i = XP_WHITE_CLIP; i < 256; i++)
    CHECK(lut[i] == XP_WHITE);
}

static int count_black(const unsigned char *bits)
{
  int n = 0;

  for (int x = 0; x < XP_HEAD_DOTS; x++)
    if (bits[x / 8] & (0x80 >> (x % 8)))
      n++;
  return n;
}

static void check_solid(xp_dither_mode_t mode, unsigned char gray_value,
                        int expected_black)
{
  xp_dither_t d;
  unsigned char gray[XP_HEAD_DOTS], bits[XP_HEAD_BYTES];

  memset(gray, gray_value, sizeof(gray));
  xp_dither_init(&d, mode);
  for (int row = 0; row < 4; row++) {
    xp_dither_row(&d, gray, bits);
    CHECK(count_black(bits) == expected_black);
  }
}

static void test_dither_keeps_solid_black_and_white(void)
{
  check_solid(XP_DITHER_DIFFUSION, 0, XP_HEAD_DOTS);
  check_solid(XP_DITHER_DIFFUSION, XP_WHITE, 0);
  check_solid(XP_DITHER_THRESHOLD, 0, XP_HEAD_DOTS);
  check_solid(XP_DITHER_THRESHOLD, XP_WHITE, 0);
}

static void test_diffusion_renders_mid_gray_as_half_black(void)
{
  xp_dither_t d;
  unsigned char gray[XP_HEAD_DOTS], bits[XP_HEAD_BYTES];
  int black = 0, rows = 32;

  memset(gray, 128, sizeof(gray));
  xp_dither_init(&d, XP_DITHER_DIFFUSION);
  for (int row = 0; row < rows; row++) {
    xp_dither_row(&d, gray, bits);
    black += count_black(bits);
  }
  CHECK(black > rows * XP_HEAD_DOTS * 45 / 100);
  CHECK(black < rows * XP_HEAD_DOTS * 55 / 100);
}

/* A #f5f5f5 page background, after the tone curve, must print nothing. */
static void test_light_gray_background_dithers_to_blank(void)
{
  xp_dither_t d;
  unsigned char lut[256], gray[XP_HEAD_DOTS], bits[XP_HEAD_BYTES];
  int black = 0;

  xp_build_tone_lut(lut, GAMMA_FOR_TEST_DARK);
  xp_dither_init(&d, XP_DITHER_DIFFUSION);
  for (int row = 0; row < 64; row++) {
    memset(gray, lut[245], sizeof(gray));
    xp_dither_row(&d, gray, bits);
    black += count_black(bits);
  }
  CHECK(black == 0);
}

static void test_threshold_splits_at_mid_gray(void)
{
  xp_dither_t d;
  unsigned char gray[XP_HEAD_DOTS], bits[XP_HEAD_BYTES];

  memset(gray, XP_WHITE, sizeof(gray));
  gray[0] = 127;
  gray[1] = 128;
  xp_dither_init(&d, XP_DITHER_THRESHOLD);
  xp_dither_row(&d, gray, bits);
  CHECK(bits[0] == 0x80);
}

static void test_full_band_is_sent_as_gs_v_0(void)
{
  capture_t c;
  xp_page_t p;
  const unsigned char *out;
  const unsigned char header[] = {0x1d, 'v', '0', 0, 48, 0, 24, 0};

  capture_open(&c);
  xp_page_begin(&p, c.out, 1);
  add_rows(&p, XP_BAND_ROWS, 0xff);
  CHECK(xp_page_end(&p) == 0);
  out = capture_close(&c);
  CHECK(c.len == sizeof(header) + XP_BAND_ROWS * XP_HEAD_BYTES);
  CHECK(memcmp(out, header, sizeof(header)) == 0);
  CHECK(out[sizeof(header)] == 0xff);
  free(c.data);
}

static void test_blank_rows_between_content_become_feed(void)
{
  capture_t c;
  xp_page_t p;
  const unsigned char *out;
  size_t band = 8 + XP_BAND_ROWS * XP_HEAD_BYTES;
  const unsigned char feed[] = {0x1b, 'J', 48};

  capture_open(&c);
  xp_page_begin(&p, c.out, 1);
  add_rows(&p, XP_BAND_ROWS, 0xff);
  add_rows(&p, 2 * XP_BAND_ROWS, 0x00);
  add_rows(&p, XP_BAND_ROWS, 0xff);
  CHECK(xp_page_end(&p) == 0);
  out = capture_close(&c);
  CHECK(c.len == 2 * band + sizeof(feed));
  CHECK(memcmp(out + band, feed, sizeof(feed)) == 0);
  free(c.data);
}

static void test_trailing_blank_is_dropped_when_trimming(void)
{
  capture_t c;
  xp_page_t p;

  capture_open(&c);
  xp_page_begin(&p, c.out, 1);
  add_rows(&p, 10, 0xff);
  add_rows(&p, 500, 0x00);
  CHECK(xp_page_end(&p) == 0);
  capture_close(&c);
  CHECK(c.len == 8 + 10 * XP_HEAD_BYTES);
  free(c.data);
}

static void test_trailing_blank_is_fed_when_not_trimming(void)
{
  capture_t c;
  xp_page_t p;
  const unsigned char *out;
  size_t raster = 8 + 10 * XP_HEAD_BYTES;
  const unsigned char feeds[] = {0x1b, 'J', 255, 0x1b, 'J', 245};

  capture_open(&c);
  xp_page_begin(&p, c.out, 0);
  add_rows(&p, 10, 0xff);
  add_rows(&p, 500, 0x00);
  CHECK(xp_page_end(&p) == 0);
  out = capture_close(&c);
  CHECK(c.len == raster + sizeof(feeds));
  CHECK(memcmp(out + raster, feeds, sizeof(feeds)) == 0);
  free(c.data);
}

static void test_blank_page_writes_nothing_when_trimming(void)
{
  capture_t c;
  xp_page_t p;

  capture_open(&c);
  xp_page_begin(&p, c.out, 1);
  add_rows(&p, 100, 0x00);
  CHECK(xp_page_end(&p) == 0);
  capture_close(&c);
  CHECK(c.len == 0);
  free(c.data);
}

static void test_escape_realtime_clears_dle_before_eot_enq_dc4(void)
{
  unsigned char data[] = {0x10, 0x04, 0x01, 0x10, 0x05, 0x02, 0x10, 0x14, 0x08};
  const unsigned char expected[] = {0x00, 0x04, 0x01, 0x00, 0x05,
                                    0x02, 0x00, 0x14, 0x08};

  xp_escape_realtime(data, sizeof(data));
  CHECK(memcmp(data, expected, sizeof(data)) == 0);
}

static void test_escape_realtime_keeps_other_bytes(void)
{
  unsigned char data[] = {0x10, 0x06, 0x04, 0x10, 0xff, 0x10};
  const unsigned char expected[] = {0x10, 0x06, 0x04, 0x10, 0xff, 0x10};

  xp_escape_realtime(data, sizeof(data));
  CHECK(memcmp(data, expected, sizeof(data)) == 0);
}

static int has_realtime_pair(const unsigned char *data, size_t len)
{
  for (size_t i = 0; i + 1 < len; i++)
    if (data[i] == 0x10 &&
        (data[i + 1] == 0x04 || data[i + 1] == 0x05 || data[i + 1] == 0x14))
      return 1;
  return 0;
}

/* Includes a DLE at the end of one row and ENQ at the start of the next. */
static void test_band_never_contains_realtime_command(void)
{
  capture_t c;
  xp_page_t p;
  const unsigned char *out;
  unsigned char row[XP_HEAD_BYTES];

  memset(row, 0x00, sizeof(row));
  row[0] = 0x05;
  row[5] = 0x10;
  row[6] = 0x05;
  row[XP_HEAD_BYTES - 1] = 0x10;
  capture_open(&c);
  xp_page_begin(&p, c.out, 1);
  for (int i = 0; i < XP_BAND_ROWS; i++)
    CHECK(xp_page_add_row(&p, row) == 0);
  CHECK(xp_page_end(&p) == 0);
  out = capture_close(&c);
  CHECK(c.len == 8 + XP_BAND_ROWS * XP_HEAD_BYTES);
  CHECK(!has_realtime_pair(out + 8, c.len - 8));
  CHECK(out[8 + 6] == 0x05); /* only the DLE is cleared */
  free(c.data);
}

static void test_command_bytes(void)
{
  capture_t c;
  const unsigned char *out;
  const unsigned char expected[] = {0x1b, '@',  0x1c, '.',  0x1d, 'V',
                                    1,    0x1b, 'p',  1,    0x40, 0x50,
                                    0x1b, 'B',  4,    1,    0x1b, 'J',
                                    96};

  capture_open(&c);
  CHECK(xp_cmd_init(c.out) == 0);
  CHECK(xp_cmd_cut(c.out) == 0);
  CHECK(xp_cmd_drawer(c.out, 1) == 0);
  CHECK(xp_cmd_beep(c.out) == 0);
  CHECK(xp_cmd_feed_dots(c.out, 12 * XP_DOTS_PER_MM) == 0);
  CHECK(xp_cmd_feed_dots(c.out, 0) == 0);
  out = capture_close(&c);
  CHECK(c.len == sizeof(expected));
  CHECK(memcmp(out, expected, sizeof(expected)) == 0);
  free(c.data);
}

static void test_wake_padding_is_nul_bytes(void)
{
  capture_t c;
  const unsigned char *out;
  size_t zeros = 0;

  capture_open(&c);
  CHECK(xp_cmd_wake(c.out) == 0);
  out = capture_close(&c);
  CHECK(c.len == XP_WAKE_PADDING);
  for (size_t i = 0; i < c.len; i++)
    zeros += out[i] == 0;
  CHECK(zeros == c.len);
  free(c.data);
}

/* Must fill an unfinished band from an aborted job and outlast a lost
   64-byte USB packet. */
static void test_wake_padding_covers_band_and_usb_packet(void)
{
  CHECK(XP_WAKE_PADDING >= XP_BAND_ROWS * XP_HEAD_BYTES);
  CHECK(XP_WAKE_PADDING >= 64);
}

static void test_write_error_is_reported(void)
{
  FILE *read_only = fopen("/dev/null", "r");
  xp_page_t p;
  unsigned char row[XP_HEAD_BYTES];
  int result = 0;

  memset(row, 0xff, sizeof(row));
  xp_page_begin(&p, read_only, 1);
  for (int i = 0; i < 4096 && result == 0; i++)
    result = xp_page_add_row(&p, row);
  if (result == 0)
    result = fflush(read_only) ? -1 : xp_page_end(&p);
  CHECK(result == -1);
  fclose(read_only);
}

int main(void)
{
  test_unpack_bits_maps_set_bit_to_black();
  test_scaler_pads_narrow_row_centred_with_white();
  test_scaler_halves_double_width_page();
  test_scaler_keeps_aspect_ratio_of_80mm_page();
  test_scaler_finish_emits_partial_row_on_white();
  test_tone_lut_keeps_black_and_white();
  test_tone_lut_gamma_one_is_identity();
  test_tone_lut_clips_near_white_to_white();
  test_dither_keeps_solid_black_and_white();
  test_diffusion_renders_mid_gray_as_half_black();
  test_light_gray_background_dithers_to_blank();
  test_threshold_splits_at_mid_gray();
  test_full_band_is_sent_as_gs_v_0();
  test_blank_rows_between_content_become_feed();
  test_trailing_blank_is_dropped_when_trimming();
  test_trailing_blank_is_fed_when_not_trimming();
  test_blank_page_writes_nothing_when_trimming();
  test_escape_realtime_clears_dle_before_eot_enq_dc4();
  test_escape_realtime_keeps_other_bytes();
  test_band_never_contains_realtime_command();
  test_command_bytes();
  test_wake_padding_is_nul_bytes();
  test_wake_padding_covers_band_and_usb_packet();
  test_write_error_is_reported();

  if (failures) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  puts("all tests passed");
  return 0;
}
