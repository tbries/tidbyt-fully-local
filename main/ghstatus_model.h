#pragma once

// GitHub status model: parses githubstatus.com responses and merges them into
// a list of non-operational services. Pure C + cJSON so it also builds on the
// host (test/host/ghstatus_test.c).
//
// Sources: github.com (Statuspage, documented API) and the GHE.com
// data-residency regions (PagerDuty status pages; undocumented endpoints used
// by their own frontend).

#include <cJSON.h>
#include <stdbool.h>
#include <stdint.h>

enum { GHS_DOTCOM, GHS_AU, GHS_EU, GHS_JP, GHS_US, GHS_SOURCES };

#define GHS_MAX_ENTRIES 24
#define GHS_NAME_LEN 32
#define GHS_ID_LEN 16

typedef enum { GHS_OK, GHS_DEGRADED, GHS_PARTIAL, GHS_MAJOR } ghs_sev_t;

extern const char *const GHS_LABELS[GHS_SOURCES];

// Non-operational services reported by one source.
typedef struct {
  struct {
    char name[GHS_NAME_LEN];
    uint8_t sev;
  } e[GHS_MAX_ENTRIES];
  int count;
} ghs_list_t;

// A region's id -> name / severity lookup tables.
typedef struct {
  struct {
    char id[GHS_ID_LEN];
    char name[GHS_NAME_LEN];
  } svc[GHS_MAX_ENTRIES];
  int nsvc;
  struct {
    char id[GHS_ID_LEN];
    uint8_t sev;
  } sev[GHS_MAX_ENTRIES];
  int nsev;
} ghs_catalog_t;

typedef struct {
  char name[GHS_NAME_LEN];
  uint8_t sev[GHS_SOURCES];  // GHS_OK where the source reports no problem
  uint8_t worst;
} ghs_service_t;

// Merged result, worst severity first, then by name.
typedef struct {
  ghs_service_t svc[GHS_MAX_ENTRIES];
  int count;
} ghs_model_t;

// www.githubstatus.com/api/v2/components.json. Maintenance counts as OK.
// Returns false if the response does not have the expected shape.
bool ghs_parse_dotcom(const cJSON *root, ghs_list_t *out);

// <region>.githubstatus.com/api/services and /api/post_enums.
bool ghs_parse_catalog(const cJSON *services, const cJSON *enums,
                       ghs_catalog_t *out);

// <region>.githubstatus.com/api/impacted_services. Sets *unknown when an id is
// missing from the catalog (the caller should refresh it); an unresolvable
// severity is reported as degraded rather than dropped.
bool ghs_parse_impacts(const cJSON *root, const ghs_catalog_t *cat,
                       ghs_list_t *out, bool *unknown);

// Merge the sources marked in `use`.
void ghs_merge(const ghs_list_t lists[GHS_SOURCES],
               const bool use[GHS_SOURCES], ghs_model_t *out);
