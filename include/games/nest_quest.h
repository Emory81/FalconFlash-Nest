#pragma once

#include <TFT_eSPI.h>

// A top-down adventure: the falcon wins back the golden eggs from nine roosts.
// Hold any button for 3 seconds while standing still to exit.
void runNestQuest(TFT_eSPI& display);

// Menu tile thumbnail, drawn from the tile's left edge.
void drawNestQuestIcon(TFT_eSPI& display, int16_t x, int16_t y);
