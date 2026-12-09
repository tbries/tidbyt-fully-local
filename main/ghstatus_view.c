#include "ghstatus_view.h"

#include <stdio.h>
#include <string.h>

#define BLACK RGB(0, 0, 0)
#define WHITE RGB(255, 255, 255)
#define GRAY RGB(120, 120, 120)
#define GREEN RGB(60, 220, 90)
#define HEADER_BG RGB(40, 40, 60)

static rgb_t sev_color(int sev) {
  switch (sev) {
    case GHS_MAJOR: return RGB(255, 40, 40);
    case GHS_PARTIAL: return RGB(255, 120, 0);
    case GHS_DEGRADED: return RGB(255, 200, 0);
    default: return GREEN;
  }
}

static const char *sev_text(int sev) {
  switch (sev) {
    case GHS_MAJOR: return "Major outage";
    case GHS_PARTIAL: return "Partial outage";
    default: return "Degraded";
  }
}

#define HOLD_MS 1500

// Text wider than the display starts left-aligned, pauses, scrolls until its
// end is visible, pauses again and repeats, so it is never blank. This is the
// length of one such cycle (0 if it fits).
static uint32_t scroll_ms(int width) {
  if (width <= CANVAS_W) return 0;
  return 2 * HOLD_MS + (uint32_t)(width - CANVAS_W) * CANVAS_MARQUEE_MS_PER_PX;
}

// x position for text of this width at t_ms; centered if it fits.
static int scroll_x(int width, uint32_t t_ms) {
  if (width <= CANVAS_W) return (CANVAS_W - width) / 2;
  uint32_t t = t_ms % scroll_ms(width);
  if (t < HOLD_MS) return 0;
  int offset = (int)((t - HOLD_MS) / CANVAS_MARQUEE_MS_PER_PX);
  int travel = width - CANVAS_W;
  return -(offset < travel ? offset : travel);
}

static void scroll_text(const font_t *font, int y, const char *text, rgb_t color,
                        uint32_t t_ms) {
  canvas_text(font, scroll_x(canvas_text_width(font, text), t_ms), y, text, color);
}

static int regions_width(const ghs_service_t *s) {
  int w = 0, space = canvas_text_width(&font_tb8, " ");
  for (int i = 0; i < GHS_SOURCES; i++) {
    if (s->sev[i] == GHS_OK) continue;
    if (w) w += space;
    w += canvas_text_width(&font_tb8, GHS_LABELS[i]);
  }
  return w;
}

// Region labels, each in its own severity color.
static void draw_regions(const ghs_service_t *s, int y, uint32_t t_ms) {
  int space = canvas_text_width(&font_tb8, " ");
  int x = scroll_x(regions_width(s), t_ms);
  bool first = true;
  for (int i = 0; i < GHS_SOURCES; i++) {
    if (s->sev[i] == GHS_OK) continue;
    if (!first) x += space;
    first = false;
    x += canvas_text(&font_tb8, x, y, GHS_LABELS[i], sev_color(s->sev[i]));
  }
}

static uint32_t page_duration(const ghs_service_t *s, uint32_t page_ms) {
  uint32_t d = page_ms, m;
  m = scroll_ms(canvas_text_width(&font_tb8, s->name));
  if (m > d) d = m;
  m = scroll_ms(canvas_text_width(&font_tb8, sev_text(s->worst)));
  if (m > d) d = m;
  m = scroll_ms(regions_width(s));
  if (m > d) d = m;
  return d;
}

static void draw_header(const char *title) {
  canvas_rect(0, 0, CANVAS_W - 1, 9, HEADER_BG);
  canvas_text_centered(&font_tb8, 1, title, WHITE);
}

static void draw_all_good(const ghs_view_t *v, uint32_t t_ms) {
  draw_header("GitHub");
  char missing[40] = "n/a:";
  bool any_fresh = false, any_missing = false;
  for (int i = 0; i < GHS_SOURCES; i++) {
    if (v->fresh[i]) {
      any_fresh = true;
    } else {
      any_missing = true;
      strncat(missing, " ", sizeof(missing) - strlen(missing) - 1);
      strncat(missing, GHS_LABELS[i], sizeof(missing) - strlen(missing) - 1);
    }
  }
  if (!any_fresh) {
    canvas_text_centered(&font_tb8, 12, "Status", GRAY);
    canvas_text_centered(&font_tb8, 21, "unavailable", GRAY);
    return;
  }
  if (!any_missing) {
    canvas_text_centered(&font_tb8, 12, "All systems", GREEN);
    canvas_text_centered(&font_tb8, 21, "operational", GREEN);
    return;
  }
  canvas_text_centered(&font_tb8, 11, "All systems", GREEN);
  canvas_text_centered(&font_tb8, 19, "operational", GREEN);
  scroll_text(&font_4x5, 27, missing, GRAY, t_ms);
}

static void draw_service(const ghs_service_t *s, uint32_t t_ms) {
  rgb_t color = sev_color(s->worst);
  canvas_rect(0, 0, CANVAS_W - 1, 10, color);
  scroll_text(&font_tb8, 2, s->name, BLACK, t_ms);
  scroll_text(&font_tb8, 13, sev_text(s->worst), color, t_ms);
  draw_regions(s, 23, t_ms);
}

uint32_t ghs_view_draw(const ghs_view_t *v, uint32_t t_ms, int *page) {
  *page = -1;
  int n = v->model ? v->model->count : 0;
  if (n == 0) {
    draw_all_good(v, t_ms);
    return 0;
  }
  uint32_t total = 0;
  for (int i = 0; i < n; i++) total += page_duration(&v->model->svc[i], v->page_ms);
  uint32_t t = t_ms % total;
  for (int k = 0; k < n; k++) {
    int idx = (v->start + k) % n;
    const ghs_service_t *s = &v->model->svc[idx];
    uint32_t d = page_duration(s, v->page_ms);
    if (t < d) {
      *page = idx;
      draw_service(s, t);
      break;
    }
    t -= d;
  }
  return total;
}
