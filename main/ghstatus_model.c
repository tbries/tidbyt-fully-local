#include "ghstatus_model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const GHS_LABELS[GHS_SOURCES] = {"DOTCOM", "AU", "EU", "JP", "US"};

static const char *str_item(const cJSON *obj, const char *key) {
  const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
  return cJSON_IsString(v) && v->valuestring[0] ? v->valuestring : NULL;
}

static void list_add(ghs_list_t *l, const char *name, ghs_sev_t sev) {
  if (sev == GHS_OK) return;
  char key[GHS_NAME_LEN] = {0};  // zero tail: models are compared with memcmp
  snprintf(key, sizeof(key), "%s", name);
  for (int i = 0; i < l->count; i++) {
    if (strcmp(l->e[i].name, key) == 0) {
      if (sev > l->e[i].sev) l->e[i].sev = sev;
      return;
    }
  }
  if (l->count >= GHS_MAX_ENTRIES) return;
  memcpy(l->e[l->count].name, key, sizeof(key));
  l->e[l->count].sev = sev;
  l->count++;
}

static ghs_sev_t dotcom_sev(const char *status) {
  if (!strcmp(status, "operational") || !strcmp(status, "under_maintenance")) {
    return GHS_OK;
  }
  if (!strcmp(status, "partial_outage")) return GHS_PARTIAL;
  if (!strcmp(status, "major_outage")) return GHS_MAJOR;
  // degraded_performance, and anything new that is not operational.
  return GHS_DEGRADED;
}

bool ghs_parse_dotcom(const cJSON *root, ghs_list_t *out) {
  memset(out, 0, sizeof(*out));
  const cJSON *comps = cJSON_GetObjectItemCaseSensitive(root, "components");
  if (!cJSON_IsArray(comps)) return false;
  const cJSON *c;
  cJSON_ArrayForEach(c, comps) {
    const char *name = str_item(c, "name");
    const char *status = str_item(c, "status");
    if (!name || !status) return false;
    // Group containers mirror their children, which are listed separately.
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(c, "group"))) continue;
    // "Visit www.githubstatus.com for more information" is not a service.
    if (strstr(name, "githubstatus.com")) continue;
    list_add(out, name, dotcom_sev(status));
  }
  return true;
}

static ghs_sev_t impact_sev(const char *name, const cJSON *rank) {
  if (!strcmp(name, "operational") || !strcmp(name, "maintenance")) return GHS_OK;
  if (!strcmp(name, "partial outage")) return GHS_PARTIAL;
  if (!strcmp(name, "outage")) return GHS_MAJOR;
  int r = cJSON_IsNumber(rank) ? rank->valueint : 1;
  return r <= 0 ? GHS_OK : r == 1 ? GHS_DEGRADED : GHS_MAJOR;
}

bool ghs_parse_catalog(const cJSON *services, const cJSON *enums,
                       ghs_catalog_t *out) {
  memset(out, 0, sizeof(*out));
  const cJSON *svcs = cJSON_GetObjectItemCaseSensitive(services, "services");
  const cJSON *pe = cJSON_GetObjectItemCaseSensitive(enums, "post_enums");
  if (!cJSON_IsArray(svcs) || !cJSON_IsArray(pe)) return false;

  const cJSON *s;
  cJSON_ArrayForEach(s, svcs) {
    const char *id = str_item(s, "id");
    const char *name = str_item(s, "display_name");
    if (!name) name = str_item(s, "name");
    if (!id || !name || out->nsvc >= GHS_MAX_ENTRIES) continue;
    snprintf(out->svc[out->nsvc].id, GHS_ID_LEN, "%s", id);
    snprintf(out->svc[out->nsvc].name, GHS_NAME_LEN, "%s", name);
    out->nsvc++;
  }

  const cJSON *e;
  cJSON_ArrayForEach(e, pe) {
    const char *type = str_item(e, "post_enum_type");
    const char *id = str_item(e, "id");
    const char *name = str_item(e, "name");
    if (!type || strcmp(type, "impacts") || !id || !name) continue;
    if (out->nsev >= GHS_MAX_ENTRIES) break;
    const char *post_type = str_item(e, "post_type");
    ghs_sev_t sev = post_type && !strcmp(post_type, "maintenance")
                        ? GHS_OK
                        : impact_sev(name, cJSON_GetObjectItemCaseSensitive(e, "rank"));
    snprintf(out->sev[out->nsev].id, GHS_ID_LEN, "%s", id);
    out->sev[out->nsev].sev = sev;
    out->nsev++;
  }
  return out->nsvc > 0 && out->nsev > 0;
}

bool ghs_parse_impacts(const cJSON *root, const ghs_catalog_t *cat,
                       ghs_list_t *out, bool *unknown) {
  memset(out, 0, sizeof(*out));
  *unknown = false;
  const cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "impacted_services");
  if (!cJSON_IsArray(arr)) return false;
  const cJSON *it;
  cJSON_ArrayForEach(it, arr) {
    const char *sid = str_item(it, "service_id");
    if (!sid) return false;
    const char *name = NULL;
    for (int i = 0; i < cat->nsvc; i++) {
      if (!strcmp(cat->svc[i].id, sid)) name = cat->svc[i].name;
    }
    if (!name) {
      *unknown = true;
      continue;
    }
    const char *vid = str_item(it, "impact_severity_id");
    int found = -1;
    for (int i = 0; vid && i < cat->nsev; i++) {
      if (!strcmp(cat->sev[i].id, vid)) found = i;
    }
    if (found < 0) *unknown = true;
    list_add(out, name, found < 0 ? GHS_DEGRADED : (ghs_sev_t)cat->sev[found].sev);
  }
  return true;
}

static int cmp_service(const void *a, const void *b) {
  const ghs_service_t *x = a, *y = b;
  if (x->worst != y->worst) return y->worst - x->worst;
  return strcmp(x->name, y->name);
}

void ghs_merge(const ghs_list_t lists[GHS_SOURCES],
               const bool use[GHS_SOURCES], ghs_model_t *out) {
  memset(out, 0, sizeof(*out));
  for (int src = 0; src < GHS_SOURCES; src++) {
    if (!use[src]) continue;
    for (int i = 0; i < lists[src].count; i++) {
      const char *name = lists[src].e[i].name;
      uint8_t sev = lists[src].e[i].sev;
      ghs_service_t *svc = NULL;
      for (int j = 0; j < out->count; j++) {
        if (!strcmp(out->svc[j].name, name)) svc = &out->svc[j];
      }
      if (!svc) {
        if (out->count >= GHS_MAX_ENTRIES) continue;
        svc = &out->svc[out->count++];
        memcpy(svc->name, name, GHS_NAME_LEN);
      }
      if (sev > svc->sev[src]) svc->sev[src] = sev;
      if (sev > svc->worst) svc->worst = sev;
    }
  }
  qsort(out->svc, out->count, sizeof(out->svc[0]), cmp_service);
}
