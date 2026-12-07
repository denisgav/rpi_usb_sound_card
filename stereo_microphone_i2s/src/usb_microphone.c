#include "usb_microphone.h"
#include "common_types.h"
#include "volume_ctrl.h"
#include "i2s_board_defines.h"

static uint32_t current_sample_rate = I2S_MIC_RATE_DEF;

//----------------------------------------
// local variables:
//----------------------------------------

static bool streaming;
static bool mute_notification_pending;
// Audio controls
// Current states
bool mute[CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_TX + 1];                  // +1 for master channel 0
uint16_t volume[CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_TX + 1];          // +1 for master channel 0
//----------------------------------------
// Functions declared in the header:
//----------------------------------------
void usb_microphone_init()
{
  board_init();

	// init device stack on configured roothub port
  tusb_rhport_init_t dev_init = { .role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_FULL };
  tusb_init(BOARD_TUD_RHPORT, &dev_init);

  if (board_init_after_tusb) {
    board_init_after_tusb();
  }

  // Init values
  streaming = false;
  mute_notification_pending = false;

  for(int ch_idx=0; ch_idx<(CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_TX + 1); ch_idx++)
  {
    mute[ch_idx] = 0;
    volume[ch_idx] = DEFAULT_VOLUME;
  }
}

static usb_microphone_mute_set_cb_t usb_microphone_mute_set_handler = NULL;
static usb_microphone_volume_set_cb_t usb_microphone_volume_set_handler = NULL;
static usb_microphone_current_sample_rate_set_cb_t usb_microphone_current_sample_rate_set_handler = NULL;
static usb_microphone_current_resolution_set_cb_t usb_microphone_current_resolution_set_handler = NULL;
static usb_microphone_current_status_set_cb_t usb_microphone_current_status_set_handler = NULL;

void usb_microphone_set_mute_set_handler(usb_microphone_mute_set_cb_t handler){
  usb_microphone_mute_set_handler = handler;
}
void usb_microphone_set_volume_set_handler(usb_microphone_volume_set_cb_t handler){
  usb_microphone_volume_set_handler = handler;
}

void usb_microphone_set_current_sample_rate_set_handler(usb_microphone_current_sample_rate_set_cb_t handler){
  usb_microphone_current_sample_rate_set_handler = handler;
}

void usb_microphone_set_current_resolution_set_handler(usb_microphone_current_resolution_set_cb_t handler){
  usb_microphone_current_resolution_set_handler = handler;
}

void usb_microphone_set_current_status_set_handler(usb_microphone_current_status_set_cb_t handler){
  usb_microphone_current_status_set_handler = handler;
}



bool usb_microphone_is_muted(void)
{
  for (unsigned ch = 0; ch <= CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_TX; ++ch)
    if (mute[ch]) return true;
  return false;
}

void usb_microphone_set_mute(bool muted)
{
  // Keep master and channel switches coherent even if the host exposes
  // only the per-channel capture switches in its mixer.
  bool changed = false;
  for (unsigned ch = 0; ch <= CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_TX; ++ch) {
    if (mute[ch] == muted) continue;
    mute[ch] = muted;
    changed = true;
    if (usb_microphone_mute_set_handler)
      usb_microphone_mute_set_handler((int8_t)ch, muted);
  }
  if (changed) mute_notification_pending = true;
}

void usb_microphone_toggle_mute(void)
{
  usb_microphone_set_mute(!usb_microphone_is_muted());
}

void usb_microphone_task()
{
	tud_task_ext(0, false); // tinyusb device task
    // UAC1 status word: interrupt pending, AudioControl origin, Feature Unit ID.
    // Retry if the previous interrupt transfer is still busy. No notification
    // is echoed for host SET_CUR requests.
    if (mute_notification_pending && tud_mounted() && !tud_suspended()) {
      const audio_interrupt_data_t event = {
        .v1 = { .bStatusType = 0x80, .bOriginator = UAC1_ENTITY_MIC_FEATURE_UNIT }
      };
      if (tud_audio_int_write(&event)) mute_notification_pending = false;
    }
}

//----------------------------------------
//----------------------------------------

//----------------------------------------
// Tiny USB functions::
//----------------------------------------

//--------------------------------------------------------------------+
// Device callbacks
//--------------------------------------------------------------------+

// Invoked when device is mounted
void tud_mount_cb(void)
{
  if (usb_microphone_is_muted()) mute_notification_pending = true;
  if(usb_microphone_current_status_set_handler){
    usb_microphone_current_status_set_handler(BLINK_MOUNTED);
  }
}

// Invoked when device is unmounted
void tud_umount_cb(void)
{
  streaming = false;
  if(usb_microphone_current_status_set_handler){
    usb_microphone_current_status_set_handler(BLINK_NOT_MOUNTED);
  }
}

// Invoked when usb bus is suspended
// remote_wakeup_en : if host allow us  to perform remote wakeup
// Within 7ms, device must draw an average of current less than 2.5 mA from bus
void tud_suspend_cb(bool remote_wakeup_en)
{
  (void)remote_wakeup_en;
  if(usb_microphone_current_status_set_handler){
    usb_microphone_current_status_set_handler(BLINK_SUSPENDED);
  }
}

// Invoked when usb bus is resumed
void tud_resume_cb(void)
{
  if(usb_microphone_current_status_set_handler){
    usb_microphone_current_status_set_handler(tud_mounted() ? (streaming ? BLINK_STREAMING : BLINK_MOUNTED) : BLINK_NOT_MOUNTED);
  }
}

//--------------------------------------------------------------------+
// Application Callback API Implementations
//--------------------------------------------------------------------+

// Capture is produced in the main loop, not the USB ISR.

bool usb_microphone_streaming(void) { return streaming && tud_audio_mounted() && !tud_suspended(); }

bool tud_audio_set_itf_cb(uint8_t rhport, tusb_control_request_t const *req) {
    (void)rhport;
    if (tu_u16_low(req->wIndex) != ITF_NUM_AUDIO_STREAMING_MIC) return true;
    uint8_t alt = tu_u16_low(req->wValue);
    if (alt > 2) return false;
    streaming = alt != 0;
    if (usb_microphone_current_status_set_handler)
        usb_microphone_current_status_set_handler(streaming ? BLINK_STREAMING : BLINK_MOUNTED);
    if (streaming && usb_microphone_current_resolution_set_handler)
        usb_microphone_current_resolution_set_handler(alt == 1 ? 16 : 24);
    return true;
}

bool tud_audio_set_itf_close_ep_cb(uint8_t rhport, tusb_control_request_t const *req) {
    (void)rhport;
    if (tu_u16_low(req->wIndex) == ITF_NUM_AUDIO_STREAMING_MIC) {
        streaming = false;
        if (usb_microphone_current_status_set_handler) usb_microphone_current_status_set_handler(BLINK_MOUNTED);
    }
    return true;
}

// UAC1 Feature Unit: signed 8.8 dB volume, one-byte mute.
bool tud_audio_set_req_entity_cb(uint8_t rhport, tusb_control_request_t const *req, uint8_t *buf) {
    (void)rhport;
    uint8_t ch = tu_u16_low(req->wValue), ctrl = tu_u16_high(req->wValue);
    if (tu_u16_low(req->wIndex) != ITF_NUM_AUDIO_CONTROL ||
        tu_u16_high(req->wIndex) != UAC1_ENTITY_MIC_FEATURE_UNIT ||
        ch > CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_TX || req->bRequest != AUDIO10_CS_REQ_SET_CUR) return false;
    if (ctrl == AUDIO10_FU_CTRL_MUTE && req->wLength == 1 && buf[0] <= 1) {
        mute[ch] = buf[0];
        if (usb_microphone_mute_set_handler) usb_microphone_mute_set_handler(ch, mute[ch]);
        return true;
    }
    if (ctrl == AUDIO10_FU_CTRL_VOLUME && req->wLength == 2) {
        int16_t v = (int16_t)((uint16_t)buf[0] | ((uint16_t)buf[1] << 8));
        if (v < -90 * 256 || v > 0 || v % 256 != 0) return false;
        volume[ch] = (uint16_t)v;
        if (usb_microphone_volume_set_handler) usb_microphone_volume_set_handler(ch, v);
        return true;
    }
    return false;
}

bool tud_audio_get_req_entity_cb(uint8_t rhport, tusb_control_request_t const *req) {
    uint8_t ch = tu_u16_low(req->wValue), ctrl = tu_u16_high(req->wValue);
    if (tu_u16_low(req->wIndex) != ITF_NUM_AUDIO_CONTROL ||
        tu_u16_high(req->wIndex) != UAC1_ENTITY_MIC_FEATURE_UNIT ||
        ch > CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_TX) return false;
    if (ctrl == AUDIO10_FU_CTRL_MUTE && req->bRequest == AUDIO10_CS_REQ_GET_CUR) {
        uint8_t m = mute[ch];
        return tud_audio_buffer_and_schedule_control_xfer(rhport, req, &m, 1);
    }
    if (ctrl == AUDIO10_FU_CTRL_VOLUME) {
        uint16_t value;
        switch (req->bRequest) {
            case AUDIO10_CS_REQ_GET_CUR: value = volume[ch]; break;
            case AUDIO10_CS_REQ_GET_MIN: value = (uint16_t)(-90 * 256); break;
            case AUDIO10_CS_REQ_GET_MAX: value = 0; break;
            case AUDIO10_CS_REQ_GET_RES: value = 256; break;
            default: return false;
        }
        uint8_t payload[2] = {(uint8_t)value, (uint8_t)(value >> 8)};
        return tud_audio_buffer_and_schedule_control_xfer(rhport, req, payload, sizeof(payload));
    }
    return false;
}

// UAC1 endpoint sampling frequency: exactly three little-endian bytes.
static bool valid_rate_request(tusb_control_request_t const *req)
{
    return req->wIndex == 0x81 && req->wValue == (AUDIO10_EP_CTRL_SAMPLING_FREQ << 8) && req->wLength == 3;
}

bool tud_audio_set_req_ep_cb(uint8_t rhport, tusb_control_request_t const *req, uint8_t *buf)
{
    (void)rhport;
    if (!valid_rate_request(req) || req->bRequest != AUDIO10_CS_REQ_SET_CUR) return false;
    uint32_t rate = (uint32_t)buf[0] | ((uint32_t)buf[1] << 8) | ((uint32_t)buf[2] << 16);
    if (rate != 16000 && rate != 24000 && rate != 32000 && rate != 48000) return false;
    if (rate != current_sample_rate) {
        current_sample_rate = rate;
        if (usb_microphone_current_sample_rate_set_handler) usb_microphone_current_sample_rate_set_handler(rate);
    }
    return true;
}

bool tud_audio_get_req_ep_cb(uint8_t rhport, tusb_control_request_t const *req)
{
    if (!valid_rate_request(req)) return false;
    // Discrete rates are advertised in the Type I descriptor. GET_CUR is
    // the UAC1 sampling-frequency read operation; there is no uniform step.
    if (req->bRequest != AUDIO10_CS_REQ_GET_CUR) return false;
    uint32_t rate = current_sample_rate;
    uint8_t payload[3] = {(uint8_t)rate, (uint8_t)(rate >> 8), (uint8_t)(rate >> 16)};
    return tud_audio_buffer_and_schedule_control_xfer(rhport, req, payload, sizeof(payload));
}
