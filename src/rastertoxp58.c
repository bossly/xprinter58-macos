/*
 * rastertoxp58 - CUPS raster filter for Xprinter / POS-58 thermal printers.
 *
 * Usage (called by CUPS): rastertoxp58 job-id user title copies options [file]
 * Reads CUPS raster (8-bit gray or 1-bit black) and writes ESC/POS to stdout.
 */
#include <cups/cups.h>
#include <cups/ppd.h>
#include <cups/raster.h>

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "escpos.h"

#define GAMMA_LIGHT 0.7
#define GAMMA_NORMAL 1.0
#define GAMMA_DARK 1.5
#define DEFAULT_FEED_MM 12
#define MAX_FEED_MM 45
#define INIT_PAUSE_MS 250

typedef struct {
  xp_dither_mode_t dither;
  double gamma;
  int trim_blank;
  int feed_dots;
  int cut_page, cut_document;
  int beep_before_page, beep_after_page;
  int beep_before_document, beep_after_document;
  int drawer1_before, drawer2_before, drawer1_after, drawer2_after;
} settings_t;

static volatile sig_atomic_t cancelled;

static void on_sigterm(int sig)
{
  (void)sig;
  cancelled = 1;
}

static int choice_is(ppd_file_t *ppd, const char *option, const char *value)
{
  ppd_choice_t *choice = ppd ? ppdFindMarkedChoice(ppd, option) : NULL;

  return choice && strcmp(choice->choice, value) == 0;
}

static int feed_dots_from_ppd(ppd_file_t *ppd)
{
  ppd_choice_t *choice = ppd ? ppdFindMarkedChoice(ppd, "FeedDist") : NULL;
  int mm = DEFAULT_FEED_MM;

  if (choice && sscanf(choice->choice, "Feed%dmm", &mm) != 1)
    mm = DEFAULT_FEED_MM;
  if (mm < 0 || mm > MAX_FEED_MM)
    mm = DEFAULT_FEED_MM;
  return mm * XP_DOTS_PER_MM;
}

static void load_settings(ppd_file_t *ppd, settings_t *s)
{
  memset(s, 0, sizeof(*s));
  s->dither = choice_is(ppd, "Dithering", "Threshold") ? XP_DITHER_THRESHOLD
                                                       : XP_DITHER_DIFFUSION;
  s->gamma = choice_is(ppd, "Darkness", "Light")  ? GAMMA_LIGHT
             : choice_is(ppd, "Darkness", "Dark") ? GAMMA_DARK
                                                  : GAMMA_NORMAL;
  s->trim_blank = !choice_is(ppd, "BlankSpace", "Keep");
  s->feed_dots = feed_dots_from_ppd(ppd);
  s->cut_page = choice_is(ppd, "Cutting", "EndOfPage");
  s->cut_document = choice_is(ppd, "Cutting", "EndOfDocument");
  s->beep_before_page = choice_is(ppd, "Beeper", "BeforePage");
  s->beep_after_page = choice_is(ppd, "Beeper", "AfterPage");
  s->beep_before_document = choice_is(ppd, "Beeper", "BeforeDocument");
  s->beep_after_document = choice_is(ppd, "Beeper", "AfterDocument");
  s->drawer1_before = choice_is(ppd, "CashDrawer", "Drawer1Before") ||
                      choice_is(ppd, "CashDrawer", "Drawer12Before");
  s->drawer2_before = choice_is(ppd, "CashDrawer", "Drawer2Before") ||
                      choice_is(ppd, "CashDrawer", "Drawer12Before");
  s->drawer1_after = choice_is(ppd, "CashDrawer", "Drawer1After") ||
                     choice_is(ppd, "CashDrawer", "Drawer12After");
  s->drawer2_after = choice_is(ppd, "CashDrawer", "Drawer2After") ||
                     choice_is(ppd, "CashDrawer", "Drawer12After");
}

/* Opens the PPD named by $PPD and applies the job options to it. */
static int open_ppd(const char *job_options, ppd_file_t **ppd)
{
  const char *path = getenv("PPD");
  cups_option_t *options = NULL;
  int num_options;

  *ppd = NULL;
  if (!path) {
    fputs("DEBUG: PPD is not set; using built-in defaults\n", stderr);
    return 0;
  }
  *ppd = ppdOpenFile(path);
  if (!*ppd) {
    fprintf(stderr, "ERROR: Unable to open PPD file %s\n", path);
    return -1;
  }
  ppdMarkDefaults(*ppd);
  num_options = cupsParseOptions(job_options, 0, &options);
  cupsMarkOptions(*ppd, num_options, options);
  cupsFreeOptions(num_options, options);
  return 0;
}

typedef enum { FORMAT_GRAY8, FORMAT_BLACK1, FORMAT_UNSUPPORTED } format_t;

static format_t page_format(const cups_page_header2_t *h)
{
  int gray = h->cupsColorSpace == CUPS_CSPACE_W ||
             h->cupsColorSpace == CUPS_CSPACE_SW;

  if (h->cupsWidth == 0 || h->cupsHeight == 0)
    return FORMAT_UNSUPPORTED;
  if (gray && h->cupsBitsPerPixel == 8 && h->cupsBytesPerLine >= h->cupsWidth)
    return FORMAT_GRAY8;
  if (h->cupsColorSpace == CUPS_CSPACE_K && h->cupsBitsPerPixel == 1 &&
      h->cupsBytesPerLine >= (h->cupsWidth + 7) / 8)
    return FORMAT_BLACK1;
  return FORMAT_UNSUPPORTED;
}

/* Tone-corrects, dithers and queues one head-width gray row. */
static int emit_row(xp_page_t *out, xp_dither_t *dither,
                    const unsigned char *lut, unsigned char *gray)
{
  unsigned char bits[XP_HEAD_BYTES];

  for (int x = 0; x < XP_HEAD_DOTS; x++)
    gray[x] = lut[gray[x]];
  xp_dither_row(dither, gray, bits);
  return xp_page_add_row(out, bits);
}

/* Reads one page of raster and writes it as ESC/POS. Returns 0 or -1. */
static int print_page(cups_raster_t *ras, const cups_page_header2_t *h,
                      const settings_t *s, const unsigned char *lut, int page)
{
  format_t format = page_format(h);
  unsigned char *line, *wide_gray;
  unsigned char gray[XP_HEAD_DOTS];
  xp_scaler_t scaler;
  xp_dither_t dither;
  xp_page_t out;
  int status = 0;

  if (format == FORMAT_UNSUPPORTED) {
    fprintf(stderr,
            "ERROR: Unsupported raster on page %d: colorspace %d, %u bits "
            "per pixel, %ux%u, %u bytes per line (need 8-bit gray or 1-bit "
            "black)\n",
            page, (int)h->cupsColorSpace, h->cupsBitsPerPixel, h->cupsWidth,
            h->cupsHeight, h->cupsBytesPerLine);
    return -1;
  }
  line = malloc(h->cupsBytesPerLine);
  wide_gray = malloc(h->cupsWidth);
  if (!line || !wide_gray) {
    fprintf(stderr, "ERROR: Out of memory for a %u-byte raster line\n",
            h->cupsBytesPerLine);
    free(line);
    free(wide_gray);
    return -1;
  }

  xp_scaler_init(&scaler, h->cupsWidth);
  xp_dither_init(&dither, s->dither);
  xp_page_begin(&out, stdout, s->trim_blank);
  for (unsigned y = 0; y < h->cupsHeight && !cancelled && status == 0; y++) {
    if (cupsRasterReadPixels(ras, line, h->cupsBytesPerLine) !=
        h->cupsBytesPerLine) {
      if (!cancelled) {
        fprintf(stderr, "ERROR: Raster data ended at line %u of %u on page %d\n",
                y, h->cupsHeight, page);
        status = -1;
      }
      break;
    }
    if (format == FORMAT_BLACK1)
      xp_unpack_bits_row(line, h->cupsWidth, wide_gray);
    if (xp_scaler_add_row(&scaler, format == FORMAT_BLACK1 ? wide_gray : line,
                          gray))
      status = emit_row(&out, &dither, lut, gray);
    if ((y & 255) == 0)
      fprintf(stderr, "INFO: Printing page %d, %u%% complete\n", page,
              100 * y / h->cupsHeight);
  }
  if (status == 0 && !cancelled && xp_scaler_finish(&scaler, gray))
    status = emit_row(&out, &dither, lut, gray);
  /* Always finish the band in progress so the printer is not left waiting
     for raster bytes, even after an error or a cancel. */
  if (xp_page_end(&out))
    status = -1;
  free(line);
  free(wide_gray);
  return status;
}

/*
 * Sends the wake-up padding and ESC @ on their own, then pauses so the printer
 * has woken and finished resetting before the first image command arrives.
 */
static int start_job(void)
{
  struct timespec pause = {0, INIT_PAUSE_MS * 1000000L};

  if (xp_cmd_wake(stdout) || xp_cmd_init(stdout) || fflush(stdout))
    return -1;
  nanosleep(&pause, NULL);
  return 0;
}

static int print_job(cups_raster_t *ras, const settings_t *s, int *pages)
{
  cups_page_header2_t header;
  unsigned char lut[256];
  int failed = 0;

  xp_build_tone_lut(lut, s->gamma);
  failed |= start_job();
  if (s->drawer1_before)
    failed |= xp_cmd_drawer(stdout, 0);
  if (s->drawer2_before)
    failed |= xp_cmd_drawer(stdout, 1);
  if (s->beep_before_document)
    failed |= xp_cmd_beep(stdout);

  while (!failed && !cancelled && cupsRasterReadHeader2(ras, &header)) {
    (*pages)++;
    fprintf(stderr, "PAGE: %d 1\n", *pages);
    if (s->beep_before_page)
      failed |= xp_cmd_beep(stdout);
    failed |= print_page(ras, &header, s, lut, *pages);
    failed |= xp_cmd_feed_dots(stdout, s->feed_dots);
    if (s->cut_page)
      failed |= xp_cmd_cut(stdout);
    if (s->beep_after_page)
      failed |= xp_cmd_beep(stdout);
  }

  if (s->cut_document)
    failed |= xp_cmd_cut(stdout);
  if (s->beep_after_document)
    failed |= xp_cmd_beep(stdout);
  if (s->drawer1_after)
    failed |= xp_cmd_drawer(stdout, 0);
  if (s->drawer2_after)
    failed |= xp_cmd_drawer(stdout, 1);
  if (fflush(stdout))
    failed = 1;
  return failed ? -1 : 0;
}

int main(int argc, char *argv[])
{
  struct sigaction action;
  cups_raster_t *ras;
  ppd_file_t *ppd;
  settings_t settings;
  int fd = STDIN_FILENO;
  int pages = 0;
  int status;

  setbuf(stderr, NULL);
  if (argc < 6 || argc > 7) {
    fputs("ERROR: Usage: rastertoxp58 job-id user title copies options [file]\n",
          stderr);
    return 1;
  }
  if (argc == 7 && (fd = open(argv[6], O_RDONLY)) == -1) {
    fprintf(stderr, "ERROR: Unable to open raster file %s: %s\n", argv[6],
            strerror(errno));
    return 1;
  }

  memset(&action, 0, sizeof(action));
  sigemptyset(&action.sa_mask);
  action.sa_handler = on_sigterm;
  sigaction(SIGTERM, &action, NULL);
  signal(SIGPIPE, SIG_IGN);

  if (open_ppd(argv[5], &ppd))
    return 1;
  load_settings(ppd, &settings);
  if (ppd)
    ppdClose(ppd);

  ras = cupsRasterOpen(fd, CUPS_RASTER_READ);
  if (!ras) {
    fputs("ERROR: Unable to read the raster stream\n", stderr);
    return 1;
  }
  status = print_job(ras, &settings, &pages);
  cupsRasterClose(ras);
  if (fd != STDIN_FILENO)
    close(fd);

  if (status) {
    fprintf(stderr, "ERROR: Printing failed on page %d (see messages above; "
                    "write error: %s)\n",
            pages, ferror(stdout) ? "yes" : "no");
    return 1;
  }
  if (cancelled) {
    fputs("INFO: Job cancelled\n", stderr);
    return 0;
  }
  if (pages == 0) {
    fputs("ERROR: No pages found in the raster stream\n", stderr);
    return 1;
  }
  fputs("INFO: Ready to print\n", stderr);
  return 0;
}
