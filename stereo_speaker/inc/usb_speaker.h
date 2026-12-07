#ifndef _USB_SPEAKER__H
#define _USB_SPEAKER__H

#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"

#include "bsp/board_api.h"
#include "tusb.h"
#include "usb_descriptors.h"

/* USB status LED: off when unmounted/suspended, 1 s full cycle when idle,
 * continuously on while streaming. Values are state identifiers, not delays. */
enum
{
  BLINK_STREAMING = 1,
  BLINK_NOT_MOUNTED = 0,
  BLINK_MOUNTED = 2,
  BLINK_SUSPENDED = 3,
};

void usb_speaker_init();
void usb_speaker_task();


// Callback functions:
typedef void (*usb_speaker_mute_set_cb_t)(int8_t bChannelNumber, int8_t mute);
typedef void (*usb_speaker_volume_set_cb_t)(int8_t bChannelNumber, int16_t volume);

typedef void (*usb_speaker_current_sample_rate_set_cb_t)(uint32_t current_sample_rate);
typedef void (*usb_speaker_current_resolution_set_cb_t)(uint8_t current_resolution);

typedef void (*usb_speaker_current_status_set_cb_t)(uint32_t blink_interval_ms);

typedef void (*usb_speaker_tud_audio_rx_done_pre_read_cb_t)(uint8_t rhport, uint16_t n_bytes_received, uint8_t func_id, uint8_t ep_out, uint8_t cur_alt_setting);
typedef void (*usb_speaker_tud_audio_tx_done_pre_load_cb_t)(uint8_t rhport, uint8_t itf, uint8_t ep_in, uint8_t cur_alt_setting);
typedef void (*usb_speaker_tud_audio_tx_done_post_load_cb_t)(uint8_t rhport, uint16_t n_bytes_copied, uint8_t itf, uint8_t ep_in, uint8_t cur_alt_setting);

void usb_speaker_set_mute_set_handler(usb_speaker_mute_set_cb_t handler);
void usb_speaker_set_volume_set_handler(usb_speaker_volume_set_cb_t handler);

void usb_speaker_set_current_sample_rate_set_handler(usb_speaker_current_sample_rate_set_cb_t handler);
void usb_speaker_set_current_resolution_set_handler(usb_speaker_current_resolution_set_cb_t handler);

void usb_speaker_set_current_status_set_handler(usb_speaker_current_status_set_cb_t handler);

void usb_speaker_set_tud_audio_rx_done_pre_read_set_handler(usb_speaker_tud_audio_rx_done_pre_read_cb_t handler);

#endif //_USB_SPEAKER__H