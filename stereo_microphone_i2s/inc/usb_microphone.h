#ifndef _USB_MICROPHONE_H_
#define _USB_MICROPHONE_H_

#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"

#include "bsp/board_api.h"
#include "tusb.h"
//#include "usb_descriptors.h"

/* USB status LED: off when unmounted/suspended, 1 s full cycle when idle,
 * continuously on while streaming. Values are state identifiers, not delays. */
enum
{
  BLINK_STREAMING = 1,
  BLINK_NOT_MOUNTED = 0,
  BLINK_MOUNTED = 2,
  BLINK_SUSPENDED = 3,
};

#define AUDIO_SAMPLE_RATE   CFG_TUD_AUDIO_FUNC_1_MAX_SAMPLE_RATE

void usb_microphone_init();
void usb_microphone_task();
bool usb_microphone_streaming(void);
// Call from the USB audio task only. Set all advertised mute controls and
// notify the host through the UAC1 AudioControl status endpoint.
void usb_microphone_set_mute(bool muted);
void usb_microphone_toggle_mute(void);
bool usb_microphone_is_muted(void); // true if any advertised mute is active

// Callback functions:
typedef void (*usb_microphone_mute_set_cb_t)(int8_t bChannelNumber, int8_t mute);
typedef void (*usb_microphone_volume_set_cb_t)(int8_t bChannelNumber, int16_t volume);

typedef void (*usb_microphone_current_sample_rate_set_cb_t)(uint32_t current_sample_rate);
typedef void (*usb_microphone_current_resolution_set_cb_t)(uint8_t current_resolution);

typedef void (*usb_microphone_current_status_set_cb_t)(uint32_t blink_interval_ms);


void usb_microphone_set_mute_set_handler(usb_microphone_mute_set_cb_t handler);
void usb_microphone_set_volume_set_handler(usb_microphone_volume_set_cb_t handler);

void usb_microphone_set_current_sample_rate_set_handler(usb_microphone_current_sample_rate_set_cb_t handler);
void usb_microphone_set_current_resolution_set_handler(usb_microphone_current_resolution_set_cb_t handler);

void usb_microphone_set_current_status_set_handler(usb_microphone_current_status_set_cb_t handler);


#endif
