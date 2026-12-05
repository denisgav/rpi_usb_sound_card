#include "volume_ctrl.h"

static uint16_t lookup_gain(bool mute, int32_t index) {
    if (mute) return 0;
    if (index < 0) index = 0;
    if (index >= (int32_t)count_of(db_to_vol)) index = count_of(db_to_vol) - 1;
    return db_to_vol[index];
}

uint16_t vol_to_db_convert(bool mute, uint16_t volume) {
    return lookup_gain(mute, (int16_t)volume + CENTER_VOLUME_INDEX);
}

uint16_t vol_to_db_convert_enc(bool mute, uint16_t volume) {
    int32_t index = (int16_t)volume + (CENTER_VOLUME_INDEX << ENC_NUM_OF_FP_BITS);
    if (index < 0) index = 0;
    return lookup_gain(mute, index >> ENC_NUM_OF_FP_BITS);
}
