#pragma once

// Drawing for the GitHub status app. Canvas-only, so the host test can render
// it too.

#include "canvas.h"
#include "ghstatus_model.h"

typedef struct {
  const ghs_model_t *model;
  bool fresh[GHS_SOURCES];  // sources with current data
  int start;                // first service page to show
  uint32_t page_ms;
} ghs_view_t;

// Draw one frame at t_ms into the app's turn. Returns how long one full cycle
// takes (0 when there is a single static screen). *page gets the service
// index on screen, or -1.
uint32_t ghs_view_draw(const ghs_view_t *v, uint32_t t_ms, int *page);
