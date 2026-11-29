#pragma once

#include <TFT_eSPI.h>

// Run down a tunnel in space: jump the holes, and walk into a wall to make it
// the floor. Hold BTN3 for 3 seconds to exit.
void runFlashyRun(TFT_eSPI& display);

// Menu tile thumbnail, drawn from the tile's left edge.
void drawFlashyRunIcon(TFT_eSPI& display, int16_t x, int16_t y);
