#ifndef _DRIVER_AUDIO_PLAY_H_
#define _DRIVER_AUDIO_PLAY_H_
#include "audio_player.h"

void driver_audio_init(audio_player_cb_t call_back);
void driver_audio_deinit(void);
void driver_audio_set_volume(uint8_t volume);

#endif