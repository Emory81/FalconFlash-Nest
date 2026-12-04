#include "audio/boot_sound.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "audio/audio_helper.h"
#include "device_config.h"

namespace {

volatile bool bootSoundActive = false;

void playBootSoundBlocking() {
  audioBegin();

  // Short, loud four-note "ba-da-da-bum" startup fanfare.
  audioPlayTone(659, 55);
  delay(15);
  audioPlayTone(784, 55);
  delay(15);
  audioPlayTone(988, 65);
  delay(15);
  // Slightly shorter finish so the DAC tone does not run out of timing headroom
  // when the display is updating on the other core.
  audioPlayTone(1319, 110);
  delay(25);
  audioEnd();
}

void bootSoundTask(void* /*param*/) {
  playBootSoundBlocking();
  bootSoundActive = false;
  vTaskDelete(nullptr);
}

}  // namespace

void kickoffBootSound() {
  static bool started = false;
  if (started || deviceConfig().audioMuted) {
    return;
  }
  started = true;
  bootSoundActive = true;
  if (xTaskCreatePinnedToCore(bootSoundTask, "boot_snd", 3072, nullptr, 3,
                              nullptr, 1) != pdPASS) {
    bootSoundActive = false;
    playBootSoundBlocking();
  }
}

void awaitBootSound() {
  const uint32_t deadline = millis() + 900;
  while (bootSoundActive && millis() < deadline) {
    delay(5);
  }
  bootSoundActive = false;
}