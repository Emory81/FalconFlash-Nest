#pragma once

#include <TFT_eSPI.h>

// Hop the falcon across roads, rivers and railway lines for as far as it can
// go. Hold BTN3 for 3 seconds to exit.
void runFlashyRoad(TFT_eSPI& display);

// Menu tile thumbnail, drawn from the tile's left edge.
void drawFlashyRoadIcon(TFT_eSPI& display, int16_t x, int16_t y);
