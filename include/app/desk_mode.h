#pragma once

#include <TFT_eSPI.h>

// Returns true when BTN1 is double-tapped to leave desk and start ordering
// (price fetch, timer, checkout). Other exits return false.
bool runDeskMode(TFT_eSPI& display);
