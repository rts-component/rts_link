#pragma once

#include "esp_err.h"
#include "audio_player.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t driver_audio_init(audio_player_cb_t call_back);
void driver_audio_deinit(void);
void driver_audio_set_volume(uint8_t volume);

#ifdef __cplusplus
}
#endif
