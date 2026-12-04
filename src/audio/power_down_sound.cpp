#include "audio/power_down_sound.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "audio/audio_helper.h"
#include "device_config.h"

namespace {

volatile bool powerDownSoundActive = false;

void playPowerDownSoundBlocking() {
  audioBegin();

  // Descending three-note shutdown chime.
  audioPlayTone(988, 100);
  delay(25);
  audioPlayTone(659, 120);
  delay(25);
  audioPlayTone(392, 200);
  delay(25);
  audioEnd();
}

void powerDownSoundTask(void* /*param*/) {
  playPowerDownSoundBlocking();
  powerDownSoundActive = false;
  vTaskDelete(nullptr);
}

}  // namespace

void startPowerDownSound() {
  if (deviceConfig().audioMuted || powerDownSoundActive) {
    return;
  }
  powerDownSoundActive = true;
  xTaskCreatePinnedToCore(powerDownSoundTask, "pwr_dn", 3072, nullptr, 3,
                          nullptr, 1);
}

void awaitPowerDownSound() {
  while (powerDownSoundActive) {
    delay(5);
  }
}