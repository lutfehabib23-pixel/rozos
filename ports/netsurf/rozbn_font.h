/* rozOS — NetSurf-এ বাংলা লেখা (ধাপ ৩৩ঝ): rozbn_font.c দেখুন */
#ifndef ROZBN_FONT_H
#define ROZBN_FONT_H
#include <stdbool.h>
#include <stddef.h>
#include <libnsfb.h>
#include "netsurf/plot_style.h"
#include "utils/errors.h"

bool rozbn_complex(const char *s, size_t len);
nserror rozbn_width(const plot_font_style_t *fs, const char *s, size_t len, int *width);
nserror rozbn_position(const plot_font_style_t *fs, const char *s, size_t len, int x, size_t *off, int *actual_x);
nserror rozbn_split(const plot_font_style_t *fs, const char *s, size_t len, int x, size_t *off, int *actual_x);
nserror rozbn_plot(nsfb_t *nsfb, const plot_font_style_t *fs, int x, int y, const char *s, size_t len);
#endif
