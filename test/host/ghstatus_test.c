// Host test for the GitHub status app: parses fixture responses with the real
// model code and renders reference frames with the real canvas/fonts.
//
//   IDF=~/esp/esp-idf
//   clang -I main -I $IDF/components/json/cJSON test/host/ghstatus_test.c \
//     main/ghstatus_model.c main/ghstatus_view.c main/canvas.c main/fonts.c \
//     $IDF/components/json/cJSON/cJSON.c -o test/host/out/ghstatus_test
//   mkdir -p test/host/out && test/host/out/ghstatus_test

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "canvas.h"
#include "ghstatus_model.h"
#include "ghstatus_view.h"

#define FIX "test/host/fixtures/ghstatus/"

static int s_failures;
static const uint8_t *s_last;

#define CHECK(cond)                                                    \
  do {                                                                 \
    if (!(cond)) {                                                     \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      s_failures++;                                                    \
    }                                                                  \
  } while (0)

void display_draw(const uint8_t *pix, int w, int h, int ch, int r, int g, int b) {
  s_last = pix;
}

static cJSON *load(const char *name) {
  char path[256];
  snprintf(path, sizeof(path), FIX "%s", name);
  FILE *f = fopen(path, "rb");
  if (!f) {
    fprintf(stderr, "missing fixture %s\n", path);
    exit(1);
  }
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  rewind(f);
  char *buf = malloc(n + 1);
  fread(buf, 1, n, f);
  buf[n] = 0;
  fclose(f);
  cJSON *root = cJSON_Parse(buf);
  free(buf);
  return root;
}

static int find(const ghs_list_t *l, const char *name) {
  for (int i = 0; i < l->count; i++) {
    if (!strcmp(l->e[i].name, name)) return l->e[i].sev;
  }
  return -1;
}

static void test_dotcom(void) {
  ghs_list_t l;
  cJSON *j = load("dotcom_green.json");
  CHECK(ghs_parse_dotcom(j, &l));
  CHECK(l.count == 0);
  cJSON_Delete(j);

  j = load("dotcom_degraded.json");
  CHECK(ghs_parse_dotcom(j, &l));
  CHECK(find(&l, "Actions") == GHS_MAJOR);
  CHECK(find(&l, "Webhooks") == GHS_PARTIAL);
  CHECK(find(&l, "Copilot") == GHS_DEGRADED);
  CHECK(find(&l, "Pages") == -1);             // maintenance excluded
  CHECK(find(&l, "Codespaces Group") == -1);  // group container skipped
  CHECK(find(&l, "Codespaces EU") == GHS_DEGRADED);
  CHECK(l.count == 4);  // info link ignored
  cJSON_Delete(j);

  j = load("dotcom_missing_status.json");
  CHECK(!ghs_parse_dotcom(j, &l));
  cJSON_Delete(j);

  CHECK(load("truncated.json") == NULL);
  CHECK(!ghs_parse_dotcom(NULL, &l));
}

static void test_region(void) {
  ghs_catalog_t cat;
  cJSON *svcs = load("eu_services.json"), *enums = load("eu_post_enums.json");
  CHECK(ghs_parse_catalog(svcs, enums, &cat));
  CHECK(cat.nsvc == 10);
  CHECK(!ghs_parse_catalog(NULL, enums, &cat) && !ghs_parse_catalog(svcs, NULL, &cat));
  CHECK(ghs_parse_catalog(svcs, enums, &cat));
  cJSON_Delete(svcs);
  cJSON_Delete(enums);

  ghs_list_t l;
  bool unknown;
  cJSON *j = load("eu_impacted_green.json");
  CHECK(ghs_parse_impacts(j, &cat, &l, &unknown) && l.count == 0 && !unknown);
  cJSON_Delete(j);

  j = load("eu_impacted_degraded.json");
  CHECK(ghs_parse_impacts(j, &cat, &l, &unknown) && !unknown);
  CHECK(find(&l, "Actions") == GHS_MAJOR);
  CHECK(find(&l, "Copilot") == GHS_PARTIAL);
  CHECK(find(&l, "Pages") == -1);  // maintenance excluded
  cJSON_Delete(j);

  j = load("eu_impacted_unknown.json");
  CHECK(ghs_parse_impacts(j, &cat, &l, &unknown) && unknown);
  CHECK(l.count == 1 && find(&l, "Issues") == GHS_DEGRADED);  // unknown severity
  cJSON_Delete(j);

  j = load("dotcom_green.json");  // wrong shape
  CHECK(!ghs_parse_impacts(j, &cat, &l, &unknown));
  cJSON_Delete(j);
}

static void test_merge(ghs_list_t lists[GHS_SOURCES], ghs_model_t *m) {
  memset(lists, 0, sizeof(ghs_list_t) * GHS_SOURCES);
  cJSON *j = load("dotcom_degraded.json");
  ghs_parse_dotcom(j, &lists[GHS_DOTCOM]);
  cJSON_Delete(j);
  ghs_catalog_t cat;
  cJSON *svcs = load("eu_services.json"), *enums = load("eu_post_enums.json");
  ghs_parse_catalog(svcs, enums, &cat);
  cJSON_Delete(svcs);
  cJSON_Delete(enums);
  bool unknown;
  j = load("eu_impacted_degraded.json");
  ghs_parse_impacts(j, &cat, &lists[GHS_EU], &unknown);
  ghs_parse_impacts(j, &cat, &lists[GHS_US], &unknown);
  cJSON_Delete(j);

  bool use[GHS_SOURCES] = {true, true, true, true, false};  // US stale
  ghs_merge(lists, use, m);
  CHECK(m->count == 4);
  CHECK(!strcmp(m->svc[0].name, "Actions") && m->svc[0].worst == GHS_MAJOR);
  CHECK(m->svc[0].sev[GHS_DOTCOM] == GHS_MAJOR && m->svc[0].sev[GHS_EU] == GHS_MAJOR);
  CHECK(m->svc[0].sev[GHS_US] == GHS_OK);  // unused source
  CHECK(!strcmp(m->svc[1].name, "Copilot") && m->svc[1].worst == GHS_PARTIAL);
  CHECK(m->svc[1].sev[GHS_DOTCOM] == GHS_DEGRADED && m->svc[1].sev[GHS_EU] == GHS_PARTIAL);
  CHECK(!strcmp(m->svc[2].name, "Webhooks"));  // partial sorts before degraded
  CHECK(!strcmp(m->svc[3].name, "Codespaces EU"));

  ghs_model_t again;
  ghs_merge(lists, use, &again);
  CHECK(memcmp(m, &again, sizeof(again)) == 0);
}

static void save(const char *name) {
  canvas_present();
  char path[128];
  snprintf(path, sizeof(path), "test/host/out/ghstatus_%s.ppm", name);
  FILE *f = fopen(path, "wb");
  fprintf(f, "P6\n%d %d\n255\n", CANVAS_W, CANVAS_H);
  fwrite(s_last, 1, CANVAS_W * CANVAS_H * 3, f);
  fclose(f);
}

// Non-background pixels in rows [y0, y1] of the last presented frame.
static int lit(int y0, int y1, uint8_t bg_r, uint8_t bg_g, uint8_t bg_b) {
  int n = 0;
  for (int y = y0; y <= y1; y++) {
    for (int x = 0; x < CANVAS_W; x++) {
      const uint8_t *p = s_last + (y * CANVAS_W + x) * 3;
      if (p[0] != bg_r || p[1] != bg_g || p[2] != bg_b) n++;
    }
  }
  return n;
}

static uint32_t render(const char *name, const ghs_view_t *v, uint32_t t, int *page) {
  canvas_clear(RGB(0, 0, 0));
  uint32_t need = ghs_view_draw(v, t, page);
  save(name);
  return need;
}

static void test_view(const ghs_model_t *m) {
  int page;
  ghs_model_t empty = {0};
  ghs_view_t v = {.model = &empty, .fresh = {1, 1, 1, 1, 1}, .page_ms = 5000};
  CHECK(render("green", &v, 0, &page) == 0 && page == -1);
  v.fresh[GHS_EU] = v.fresh[GHS_JP] = false;
  render("green_partial", &v, 0, &page);
  memset(v.fresh, 0, sizeof(v.fresh));
  render("unavailable", &v, 0, &page);

  v.model = m;
  memset(v.fresh, 1, sizeof(v.fresh));
  uint32_t total = render("page_actions", &v, 0, &page);
  CHECK(page == 0);
  CHECK(total >= 4 * 5000);
  render("page_copilot", &v, 5000, &page);
  CHECK(page == 1);
  // "Partial outage" is a little wider than the display: it must still be
  // visible from the first frame of the page.
  CHECK(lit(13, 20, 0, 0, 0) > 0);
  v.start = 2;  // a later turn continues after the last page shown
  render("page_webhooks", &v, 0, &page);
  CHECK(page == 2);

  // All five regions plus a long name: both rows must scroll.
  ghs_model_t wide = {.count = 1};
  snprintf(wide.svc[0].name, GHS_NAME_LEN, "Copilot AI Model Providers");
  for (int i = 0; i < GHS_SOURCES; i++) wide.svc[0].sev[i] = 1 + i % 3;
  wide.svc[0].worst = GHS_MAJOR;
  v.model = &wide;
  v.start = 0;
  CHECK(render("wide_t0", &v, 0, &page) > 5000);  // scrolling needs longer
  CHECK(lit(2, 9, 255, 40, 40) > 0);                // name visible at once
  CHECK(lit(23, 30, 0, 0, 0) > 0);                  // regions visible at once
  render("wide_t4000", &v, 4000, &page);
}

int main(void) {
  test_dotcom();
  test_region();
  ghs_list_t lists[GHS_SOURCES];
  ghs_model_t m;
  test_merge(lists, &m);
  test_view(&m);
  if (s_failures) {
    fprintf(stderr, "%d failure(s)\n", s_failures);
    return 1;
  }
  printf("ghstatus_test: all checks passed\n");
  return 0;
}
