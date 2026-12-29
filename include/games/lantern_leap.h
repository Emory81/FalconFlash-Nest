#pragma once

#include <TFT_eSPI.h>

// A paper lantern bouncing through a night forest, in time with the music:
// press to jump the brambles and ponds. Hold BTN3 for 3 seconds on the level
// screen to exit.
void runLanternLeap(TFT_eSPI& display);

// Menu tile thumbnail, drawn from the tile's left edge.
void drawLanternLeapIcon(TFT_eSPI& display, int16_t x, int16_t y);
