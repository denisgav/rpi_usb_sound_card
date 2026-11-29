#include "usb_speaker.h"
#include "common_types.h"
#include "volume_ctrl.h"

// List of supported sample rates
#if defined(__RX__)
  const uint32_t sample_rates[] = {44100, 48000, 88200, 96000};
#else
  const uint32_t sample_rates[] = {44100, 48000, 88200, 96000};
#endif

uint32_t current_sample_rate  = 48000;

#define N_SAMPLE_RATES  TU_ARRAY_SIZE(sample_rates)

//----------------------------------------
// local variables:
//----------------------------------------

// Audio controls
// Current states
int8_t mute[CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX + 1];       // +1 for master channel 0
int16_t volume[CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX + 1];    // +1 for master channel 0

// Resolution per format
const uint8_t resolutions_per_format[1] = {CFG_TUD_AUDIO_FUNC_1_RESOLUTION_RX};
// const uint8_t resolutions_per_format[CFG_TUD_AUDIO_FUNC_1_N_FORMATS] = {CFG_TUD_AUDIO_FUNC_1_FORMAT_1_RESOLUTION_RX,
//                                                                         CFG_TUD_AUDIO_FUNC_1_FORMAT_2_RESOLUTION_RX,
//                                                                         CFG_TUD_AUDIO_FUNC_1_FORMAT_3_RESOLUTION_RX};
// Current resolution, update on format change
uint8_t current_resolution = CFG_TUD_AUDIO_FUNC_1_RESOLUTION_RX; //CFG_TUD_AUDIO_FUNC_1_FORMAT_1_RESOLUTION_RX;

//----------------------------------------
// Functions declared in the header:
//----------------------------------------
void usb_speaker_init()
{
	board_init();

  // init device stack on configured roothub port
  tusb_rhport_init_t dev_init = {
      .role = TUSB_ROLE_DEVICE,
      .speed = TUSB_SPEED_AUTO};
  tusb_init(BOARD_TUD_RHPORT, &dev_init);

  if (board_init_after_tusb) {
    board_init_after_tusb();
  }

  for(int ch_idx = 0; ch_idx < CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX + 1; ch_idx++){
    mute[ch_idx] = 0;
    volume[ch_idx] = MAX_VOLUME;
  }

  TU_LOG1("Headset running\r\n");
}

static usb_speaker_mute_set_cb_t usb_speaker_mute_set_handler = NULL;
static usb_speaker_volume_set_cb_t usb_speaker_volume_set_handler = NULL;
static usb_speaker_current_sample_rate_set_cb_t usb_speaker_current_sample_rate_set_handler = NULL;
static usb_speaker_current_resolution_set_cb_t usb_speaker_current_resolution_set_handler = NULL;
static usb_speaker_current_status_set_cb_t usb_speaker_current_status_set_handler = NULL;
static usb_speaker_tud_audio_rx_done_pre_read_cb_t usb_speaker_tud_audio_rx_done_pre_read_handler = NULL;

void usb_speaker_set_mute_set_handler(usb_speaker_mute_set_cb_t handler){
	usb_speaker_mute_set_handler = handler;
}
void usb_speaker_set_volume_set_handler(usb_speaker_volume_set_cb_t handler){
	usb_speaker_volume_set_handler = handler;
}

void usb_speaker_set_current_sample_rate_set_handler(usb_speaker_current_sample_rate_set_cb_t handler){
	usb_speaker_current_sample_rate_set_handler = handler;
}

void usb_speaker_set_current_resolution_set_handler(usb_speaker_current_resolution_set_cb_t handler){
	usb_speaker_current_resolution_set_handler = handler;
}

void usb_speaker_set_current_status_set_handler(usb_speaker_current_status_set_cb_t handler){
  usb_speaker_current_status_set_handler = handler;
}

void usb_speaker_set_tud_audio_rx_done_pre_read_set_handler(usb_speaker_tud_audio_rx_done_pre_read_cb_t handler){
	usb_speaker_tud_audio_rx_done_pre_read_handler = handler;
}

void usb_speaker_task()
{
  tud_task(); // TinyUSB device task
}

//----------------------------------------
//----------------------------------------

//--------------------------------------------------------------------+
// Device callbacks
//--------------------------------------------------------------------+

// Invoked when device is mounted
void tud_mount_cb(void)
{
  if(usb_speaker_current_status_set_handler){
    usb_speaker_current_status_set_handler(BLINK_MOUNTED);
  }
}

// Invoked when device is unmounted
void tud_umount_cb(void)
{
  if(usb_speaker_current_status_set_handler){
    usb_speaker_current_status_set_handler(BLINK_NOT_MOUNTED);
  }
}

// Invoked when usb bus is suspended
// remote_wakeup_en : if host allow us  to perform remote wakeup
// Within 7ms, device must draw an average of current less than 2.5 mA from bus
void tud_suspend_cb(bool remote_wakeup_en)
{
  (void)remote_wakeup_en;
  if(usb_speaker_current_status_set_handler){
    usb_speaker_current_status_set_handler(BLINK_SUSPENDED);
  }
}

// Invoked when usb bus is resumed
void tud_resume_cb(void)
{
  if(usb_speaker_current_status_set_handler){
    usb_speaker_current_status_set_handler(tud_mounted() ? BLINK_MOUNTED : BLINK_NOT_MOUNTED);
  }
}

//--------------------------------------------------------------------+
// UAC1 Helper Functions
//--------------------------------------------------------------------+

static bool audio10_set_req_ep(tusb_control_request_t const *p_request, uint8_t *pBuff) {
  uint8_t ctrlSel = TU_U16_HIGH(p_request->wValue);

  switch (ctrlSel) {
    case AUDIO10_EP_CTRL_SAMPLING_FREQ:
      if (p_request->bRequest == AUDIO10_CS_REQ_SET_CUR) {
        // Request uses 3 bytes
        TU_VERIFY(p_request->wLength == 3);

        current_sample_rate = tu_unaligned_read32(pBuff) & 0x00FFFFFF;

        if(usb_speaker_current_sample_rate_set_handler)
        {
          usb_speaker_current_sample_rate_set_handler(current_sample_rate);
        }

        TU_LOG2("EP set current freq: %" PRIu32 "\r\n", current_sample_rate);

        return true;
      }
      break;

    // Unknown/Unsupported control
    default:
      TU_BREAKPOINT();
      return false;
  }

  return false;
}

static bool audio10_get_req_ep(uint8_t rhport, tusb_control_request_t const *p_request) {
  uint8_t ctrlSel = TU_U16_HIGH(p_request->wValue);

  switch (ctrlSel) {
    case AUDIO10_EP_CTRL_SAMPLING_FREQ:
      if (p_request->bRequest == AUDIO10_CS_REQ_GET_CUR) {
        TU_LOG2("EP get current freq\r\n");

        uint8_t freq[3];
        freq[0] = (uint8_t) (current_sample_rate & 0xFF);
        freq[1] = (uint8_t) ((current_sample_rate >> 8) & 0xFF);
        freq[2] = (uint8_t) ((current_sample_rate >> 16) & 0xFF);
        return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, freq, sizeof(freq));
      }
      break;

    //   else if (request->bRequest == AUDIO_CS_REQ_RANGE)
    // {
    //   audio_control_range_4_n_t(N_SAMPLE_RATES) rangef =
    //   {
    //     .wNumSubRanges = tu_htole16(N_SAMPLE_RATES)
    //   };
    //   TU_LOG1("Clock get %d freq ranges\r\n", N_SAMPLE_RATES);
    //   for(uint8_t i = 0; i < N_SAMPLE_RATES; i++)
    //   {
    //     rangef.subrange[i].bMin = (int32_t) sample_rates[i];
    //     rangef.subrange[i].bMax = (int32_t) sample_rates[i];
    //     rangef.subrange[i].bRes = 0;
    //     TU_LOG1("Range %d (%d, %d, %d)\r\n", i, (int)rangef.subrange[i].bMin, (int)rangef.subrange[i].bMax, (int)rangef.subrange[i].bRes);
    //   }

    //   return tud_audio_buffer_and_schedule_control_xfer(rhport, (tusb_control_request_t const *)request, &rangef, sizeof(rangef));
    // }

    // Unknown/Unsupported control
    default:
      TU_BREAKPOINT();
      return false;
  }

  return false;
}

static bool audio10_set_req_entity(tusb_control_request_t const *p_request, uint8_t *pBuff) {
  uint8_t channelNum = TU_U16_LOW(p_request->wValue);
  uint8_t ctrlSel = TU_U16_HIGH(p_request->wValue);
  uint8_t entityID = TU_U16_HIGH(p_request->wIndex);

  // If request is for our feature unit
  if (entityID == UAC1_ENTITY_FEATURE_UNIT) {
    // Channel number is host-controlled (0..255) but mute[]/volume[] hold only
    // CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX + 1 entries - reject out-of-range (STALL)
    TU_VERIFY(channelNum <= CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX);

    switch (ctrlSel) {
      case AUDIO10_FU_CTRL_MUTE:
        switch (p_request->bRequest) {
          case AUDIO10_CS_REQ_SET_CUR:
            // Only 1st form is supported
            TU_VERIFY(p_request->wLength == 1);

            mute[channelNum] = pBuff[0];

            if(usb_speaker_mute_set_handler)
            {
              usb_speaker_mute_set_handler(channelNum, mute[channelNum]);
            }

            TU_LOG2("    Set Mute: %d of channel: %u\r\n", mute[channelNum], channelNum);
            return true;

          default:
            return false; // not supported
        }

      case AUDIO10_FU_CTRL_VOLUME:
        switch (p_request->bRequest) {
          case AUDIO10_CS_REQ_SET_CUR:
            // Only 1st form is supported
            TU_VERIFY(p_request->wLength == 2);

            volume[channelNum] = (int16_t)tu_unaligned_read16(pBuff); // / 256;

            if(usb_speaker_volume_set_handler)
            {
              usb_speaker_volume_set_handler(channelNum, volume[channelNum]);
            }

            TU_LOG2("    Set Volume: %d dB of channel: %u\r\n", volume[channelNum], channelNum);
            return true;

          default:
            return false; // not supported
        }

        // Unknown/Unsupported control
      default:
        TU_BREAKPOINT();
        return false;
    }
  }

  return false;
}

static bool audio10_get_req_entity(uint8_t rhport, tusb_control_request_t const *p_request) {
  uint8_t channelNum = TU_U16_LOW(p_request->wValue);
  uint8_t ctrlSel = TU_U16_HIGH(p_request->wValue);
  uint8_t entityID = TU_U16_HIGH(p_request->wIndex);

  // If request is for our feature unit
  if (entityID == UAC1_ENTITY_FEATURE_UNIT) {
    // Channel number is host-controlled (0..255) but mute[]/volume[] hold only
    // CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX + 1 entries - reject out-of-range (STALL)
    TU_VERIFY(channelNum <= CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX);

    switch (ctrlSel) {
      case AUDIO10_FU_CTRL_MUTE:
        // Audio control mute cur parameter block consists of only one byte - we thus can send it right away
        // There does not exist a range parameter block for mute
        TU_LOG2("    Get Mute of channel: %u\r\n", channelNum);
        return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &mute[channelNum], 1);

      case AUDIO10_FU_CTRL_VOLUME:
        switch (p_request->bRequest) {
          case AUDIO10_CS_REQ_GET_CUR:
            TU_LOG2("    Get Volume of channel: %u\r\n", channelNum);
            {
              //int16_t vol = (int16_t) volume[channelNum];
              //vol = vol * 256; // convert to 1/256 dB units
              int16_t vol = (int16_t) volume[channelNum];
              return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &vol, sizeof(vol));
            }

          case AUDIO10_CS_REQ_GET_MIN:
            TU_LOG2("    Get Volume min of channel: %u\r\n", channelNum);
            {
              //int16_t min = -90; // -90 dB
              //min = min * 256; // convert to 1/256 dB units
              int16_t min = MIN_VOLUME_ENC;
              return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &min, sizeof(min));
            }

          case AUDIO10_CS_REQ_GET_MAX:
            TU_LOG2("    Get Volume max of channel: %u\r\n", channelNum);
            {
              // int16_t max = 30; // +30 dB
              // max = max * 256; // convert to 1/256 dB units
              int16_t max = MAX_VOLUME_ENC;
              return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &max, sizeof(max));
            }

          case AUDIO10_CS_REQ_GET_RES:
            TU_LOG2("    Get Volume res of channel: %u\r\n", channelNum);
            {
              //int16_t res = 128; // 0.5 dB
              int16_t res = VOLUME_RESOLUTION_ENC;
              return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &res, sizeof(res));
            }
            // Unknown/Unsupported control
          default:
            TU_BREAKPOINT();
            return false;
        }
        break;

        // Unknown/Unsupported control
      default:
        TU_BREAKPOINT();
        return false;
    }
  }

  return false;
}

//--------------------------------------------------------------------+
// Main Callback Functions
//--------------------------------------------------------------------+

bool tud_audio_set_itf_cb(uint8_t rhport, tusb_control_request_t const * p_request)
{
  (void)rhport;
  uint8_t const itf = tu_u16_low(tu_le16toh(p_request->wIndex));
  uint8_t const alt = tu_u16_low(tu_le16toh(p_request->wValue));

  TU_LOG2("Set interface %d alt %d\r\n", itf, alt);
  if (ITF_NUM_AUDIO_STREAMING_SPK == itf && alt != 0)
  {
    if(usb_speaker_current_status_set_handler){
      usb_speaker_current_status_set_handler(BLINK_STREAMING);
    }
  }

  // Clear buffer when streaming format is changed
  //spk_data_size = 0;
  if(alt != 0)
  {
    current_resolution = resolutions_per_format[alt-1];
    if(usb_speaker_current_resolution_set_handler)
    {
    	usb_speaker_current_resolution_set_handler(current_resolution);
    }
  }

  return true;
}

// Invoked when audio class specific set request received for an EP
bool tud_audio_set_req_ep_cb(uint8_t rhport, tusb_control_request_t const *p_request, uint8_t *pBuff) {
  (void) rhport;
  (void) pBuff;

  if (tud_audio_version() == 1) {
    return audio10_set_req_ep(p_request, pBuff);
  } else if (tud_audio_version() == 2) {
    // We do not support any requests here
  }

  return false;// Yet not implemented
}

// Invoked when audio class specific get request received for an EP
bool tud_audio_get_req_ep_cb(uint8_t rhport, tusb_control_request_t const *p_request) {
  (void) rhport;

  if (tud_audio_version() == 1) {
    return audio10_get_req_ep(rhport, p_request);
  } else if (tud_audio_version() == 2) {
    // We do not support any requests here
  }

  return false;// Yet not implemented
}

// Invoked when audio class specific set request received for an entity
bool tud_audio_set_req_entity_cb(uint8_t rhport, tusb_control_request_t const *p_request, uint8_t *buf) {
  (void) rhport;

  if (tud_audio_version() == 1) {
    return audio10_set_req_entity(p_request, buf);
  }

  return false;
}

// Invoked when audio class specific get request received for an entity
bool tud_audio_get_req_entity_cb(uint8_t rhport, tusb_control_request_t const *p_request) {
  (void) rhport;

  if (tud_audio_version() == 1) {
    return audio10_get_req_entity(rhport, p_request);
  }

  return false;
}

bool tud_audio_set_itf_close_ep_cb(uint8_t rhport, tusb_control_request_t const * p_request) {
  (void) rhport;

  uint8_t const itf = tu_u16_low(p_request->wIndex);
  uint8_t const alt = tu_u16_low(p_request->wValue);

  if (ITF_NUM_AUDIO_STREAMING_SPK == itf && alt == 0) {
    usb_speaker_current_status_set_handler(BLINK_MOUNTED);
  }

  return true;
}

void tud_audio_feedback_params_cb(uint8_t func_id, uint8_t alt_itf, audio_feedback_params_t *feedback_param) {
  (void) func_id;
  (void) alt_itf;
  // Set feedback method to fifo counting
  feedback_param->method = AUDIO_FEEDBACK_METHOD_FIFO_COUNT;
  feedback_param->sample_freq = current_sample_rate;

  // About FIFO threshold:
  //
  // By default the threshold is set to half FIFO size, which works well in most cases,
  // you can reduce the threshold to have less latency.
  //
  // For example, here we could set the threshold to 2 ms of audio data, as audio_task() read audio data every 1 ms,
  // having 2 ms threshold allows some margin and a quick response:
  //
  // feedback_param->fifo_count.fifo_threshold =
  //    current_sample_rate * CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX * CFG_TUD_AUDIO_FUNC_1_N_BYTES_PER_SAMPLE_RX / 1000 * 2;
}

bool tud_audio_rx_done_isr(uint8_t rhport, uint16_t n_bytes_received,
                           uint8_t func_id, uint8_t ep_out,
                           uint8_t cur_alt_setting)
{
  (void)rhport;
  (void)func_id;
  (void)ep_out;
  (void)cur_alt_setting;

  if(usb_speaker_tud_audio_rx_done_pre_read_handler)
  {
  	usb_speaker_tud_audio_rx_done_pre_read_handler(rhport, n_bytes_received, func_id, ep_out, cur_alt_setting);
  }  

  return true;
}