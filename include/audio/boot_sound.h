#pragma once

// Start the boot fanfare once per wake (no-op if already started or muted).
// Runs on a background task so the display can come up while it plays.
void kickoffBootSound();

// Blocks until the fanfare finishes (returns immediately if not playing).
void awaitBootSound();