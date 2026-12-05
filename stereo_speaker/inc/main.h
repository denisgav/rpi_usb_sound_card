#ifndef MAIN__H
#define MAIN__H

#include "i2s_board_defines.h"
#include "i2c_board_defines.h"
#include "board_defines.h"

#include "speaker_settings.h"

#define SAMPLE_BUFFER_SIZE  ((CFG_TUD_AUDIO_FUNC_1_MAX_SAMPLE_RATE_FS + 999u) / 1000u + 1u) // asynchronous headroom

//-------------------------

#endif //MAIN__H
