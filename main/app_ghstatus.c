// GitHub status: github.com plus the GHE.com data-residency regions, from
// githubstatus.com. Shows "All systems operational" or cycles through the
// services that are degraded or down, with the regions affected.
// Config: page_secs (default 5), demo (fake outages, no network).

#include <esp_log.h>
#include <esp_timer.h>
#include <stdio.h>
#include <string.h>

#include "app_api.h"
#include "ghstatus_model.h"
#include "ghstatus_view.h"
#include "http_util.h"

static const char *TAG = "app_ghstatus";

#define REFRESH_US (120 * 1000000LL)     // endpoints are cached for 60 s
#define STALE_US (10 * 60 * 1000000LL)    // drop a source's data after this
#define CATALOG_US (6 * 3600 * 1000000LL)  // re-read region service names
#define MAX_DOTCOM (32 * 1024)
#define MAX_REGION (16 * 1024)

static const char *const HOSTS[GHS_SOURCES] = {"www", "au", "eu", "jp", "us"};

static struct {
  ghs_list_t list[GHS_SOURCES];
  int64_t ok_us[GHS_SOURCES];  // last successful fetch, 0 = never
  ghs_catalog_t catalog[GHS_SOURCES];  // unused for GHS_DOTCOM
  int64_t catalog_us[GHS_SOURCES];
  int64_t fetched_us;
  ghs_model_t model;
  bool fresh[GHS_SOURCES];
  bool demo;
  int start;      // first page of the next turn
  int last_page;  // last page drawn this turn
} s = {.last_page = -1};

static cJSON *get_json(const char *host, const char *path, size_t max) {
  char url[96];
  snprintf(url, sizeof(url), "https://%s.githubstatus.com%s", host, path);
  static const char *const headers[] = {"Accept", "application/json", NULL};
  http_response_t resp;
  esp_err_t err = http_request("GET", url, headers, NULL, max, &resp);
  cJSON *root = NULL;
  if (err == ESP_OK && resp.status == 200 && resp.body) {
    root = cJSON_Parse(resp.body);
  }
  if (!root) {
    ESP_LOGW(TAG, "%s: %s (status %d)", url, esp_err_to_name(err), resp.status);
  }
  http_response_free(&resp);
  return root;
}

static bool load_catalog(int src) {
  cJSON *svcs = get_json(HOSTS[src], "/api/services", MAX_REGION);
  cJSON *enums = svcs ? get_json(HOSTS[src], "/api/post_enums", MAX_REGION) : NULL;
  ghs_catalog_t cat;
  bool ok = svcs && enums && ghs_parse_catalog(svcs, enums, &cat);
  cJSON_Delete(svcs);
  cJSON_Delete(enums);
  if (ok) {
    s.catalog[src] = cat;
    s.catalog_us[src] = esp_timer_get_time();
  } else {
    ESP_LOGW(TAG, "%s: bad service catalog", HOSTS[src]);
  }
  return ok;
}

static bool fetch_region(int src) {
  cJSON *root = get_json(HOSTS[src], "/api/impacted_services", MAX_REGION);
  if (!root) return false;
  // Names and severities live in a separate catalog, only needed (and only
  // fetched) while something is impacted.
  const cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "impacted_services");
  if (cJSON_GetArraySize(arr) > 0) {
    int64_t now = esp_timer_get_time();
    if (!s.catalog_us[src] || now - s.catalog_us[src] > CATALOG_US) load_catalog(src);
    if (!s.catalog_us[src]) {
      cJSON_Delete(root);
      return false;
    }
  }
  ghs_list_t list;
  bool unknown;
  bool ok = ghs_parse_impacts(root, &s.catalog[src], &list, &unknown);
  // A new service or severity id: re-read the catalog once and retry.
  if (ok && unknown && load_catalog(src)) {
    ok = ghs_parse_impacts(root, &s.catalog[src], &list, &unknown);
  }
  cJSON_Delete(root);
  if (!ok) {
    ESP_LOGW(TAG, "%s: unexpected impacted_services", HOSTS[src]);
    return false;
  }
  s.list[src] = list;
  return true;
}

static bool fetch_dotcom(void) {
  cJSON *root = get_json(HOSTS[GHS_DOTCOM], "/api/v2/components.json", MAX_DOTCOM);
  if (!root) return false;
  ghs_list_t list;
  bool ok = ghs_parse_dotcom(root, &list);
  cJSON_Delete(root);
  if (!ok) {
    ESP_LOGW(TAG, "www: unexpected components.json");
    return false;
  }
  s.list[GHS_DOTCOM] = list;
  return true;
}

static void set_model(const bool use[GHS_SOURCES]) {
  ghs_model_t model;
  ghs_merge(s.list, use, &model);
  if (memcmp(&model, &s.model, sizeof(model)) != 0) {
    s.model = model;
    s.start = 0;
    s.last_page = -1;
  }
}

static void load_demo(void) {
  memset(s.list, 0, sizeof(s.list));
  ghs_list_t *l = s.list;
  l[GHS_DOTCOM] = (ghs_list_t){{{"Actions", GHS_MAJOR},
                                {"Copilot AI Model Providers", GHS_DEGRADED},
                                {"Webhooks", GHS_DEGRADED}},
                               3};
  l[GHS_EU] = (ghs_list_t){{{"Actions", GHS_PARTIAL}}, 1};
  l[GHS_US] = (ghs_list_t){{{"Actions", GHS_PARTIAL}}, 1};
  l[GHS_JP] = (ghs_list_t){{{"Copilot AI Model Providers", GHS_DEGRADED}}, 1};
  l[GHS_AU] = (ghs_list_t){{{"Pages", GHS_PARTIAL}}, 1};
  bool use[GHS_SOURCES];
  for (int i = 0; i < GHS_SOURCES; i++) use[i] = s.fresh[i] = true;
  set_model(use);
}

static bool ghstatus_prepare(const cJSON *cfg) {
  bool demo = cfg_bool(cfg, "demo", false);
  if (demo != s.demo) {
    // Switching in or out of demo mode: start over with real data.
    memset(s.list, 0, sizeof(s.list));
    memset(s.ok_us, 0, sizeof(s.ok_us));
    s.fetched_us = 0;
    s.demo = demo;
  }
  if (demo) {
    load_demo();
  } else {
    int64_t now = esp_timer_get_time();
    if (!s.fetched_us || now - s.fetched_us >= REFRESH_US) {
      for (int i = 0; i < GHS_SOURCES; i++) {
        if (i == GHS_DOTCOM ? fetch_dotcom() : fetch_region(i)) {
          s.ok_us[i] = esp_timer_get_time();
        }
      }
      s.fetched_us = esp_timer_get_time();
    }
    now = esp_timer_get_time();
    bool use[GHS_SOURCES];
    for (int i = 0; i < GHS_SOURCES; i++) {
      use[i] = s.fresh[i] = s.ok_us[i] && now - s.ok_us[i] < STALE_US;
    }
    set_model(use);
    ESP_LOGI(TAG, "%d service(s) affected; sources %d%d%d%d%d", s.model.count,
             s.fresh[0], s.fresh[1], s.fresh[2], s.fresh[3], s.fresh[4]);
  }
  // Continue where the previous turn stopped.
  if (s.last_page >= 0 && s.model.count) s.start = (s.last_page + 1) % s.model.count;
  s.last_page = -1;
  return true;
}

static uint32_t ghstatus_draw(const cJSON *cfg, uint32_t t_ms) {
  int secs = cfg_int(cfg, "page_secs", 5);
  if (secs < 1) secs = 1;
  ghs_view_t v = {.model = &s.model, .start = s.start, .page_ms = secs * 1000};
  memcpy(v.fresh, s.fresh, sizeof(v.fresh));
  int page;
  uint32_t need = ghs_view_draw(&v, t_ms, &page);
  if (page >= 0) s.last_page = page;
  return need;
}

const app_t app_ghstatus = {"ghstatus", ghstatus_prepare, ghstatus_draw};
