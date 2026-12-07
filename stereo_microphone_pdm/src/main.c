/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2020 Reinhard Panhuber
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 *
 */

/* plot_audio_samples.py requires following modules:
 * $ sudo apt install libportaudio
 * $ pip3 install sounddevice matplotlib
 *
 * Then run
 * $ python3 plot_audio_samples.py
 */

#include <stdio.h>
#include <string.h>

#include <pico/stdlib.h>

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"

#include "usb_microphone.h"
#include "main.h"

#include "pdm/pdm_microphone.h"
#include "volume_ctrl.h"

#include "board_defines.h"
#include "pdm_board_defines.h"
#include "microphone_settings.h"

//--------------------------------------------------------------------+
// MACRO CONSTANT TYPEDEF PROTYPES
//--------------------------------------------------------------------+
#define SAMPLE_BUFFER_SIZE  (PDM_MIC_RATE_DEF/1000)


// PDM configuration
machine_pdm_obj_t* pdm0 = NULL;
machine_pdm_obj_t* pdm1 = NULL;

// variables
int16_t sample_buffer_l[SAMPLE_BUFFER_SIZE];
int16_t sample_buffer_r[SAMPLE_BUFFER_SIZE];

typedef int16_t usb_audio_sample;

microphone_settings_t microphone_settings;


// Audio test data, 4 channels muxed together, buffer[0] for CH0, buffer[1] for CH1, buffer[2] for CH2, buffer[3] for CH3
volatile uint32_t usb_capture_dropped_blocks;
usb_audio_sample usb_dummy_buffer[CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_TX*CFG_TUD_AUDIO_FUNC_1_MAX_SAMPLE_RATE/1000];

//-------------------------
// callback functions
//-------------------------
void usb_microphone_mute_handler(int8_t bChannelNumber, int8_t mute_in);
void usb_microphone_volume_handler(int8_t bChannelNumber, int16_t volume_in);
void usb_microphone_current_sample_rate_handler(uint32_t current_sample_rate_in);
void usb_microphone_current_resolution_handler(uint8_t current_resolution_in);
void usb_microphone_current_status_set_handler(uint32_t blink_interval_ms_in);

//-------------------------

static bool microphone_capture_task(void);
static void usb_audio_thread(void *arg);
static void led_blinking_task(void *arg);
static void button_task(void *arg);

// Single-element mailboxes: only the latest state matters.
static QueueHandle_t blink_queue;
static TaskHandle_t audio_task_handle;
#define AUDIO_DRAIN_MAX_BLOCKS 8u
#define BUTTON_POLL_MS 5u
#define BUTTON_DEBOUNCE_SAMPLES 4u

void refresh_pdm_connections()
{
  microphone_settings.samples_in_i2s_frame_min = (microphone_settings.sample_rate)    /1000;
  microphone_settings.samples_in_i2s_frame_max = (microphone_settings.sample_rate+999)/1000;

  pdm0 = create_machine_pdm_stopped(0, PDM_MIC_0_DATA, PDM_MIC_0_CLK);
  if (!pdm0) panic("PDM0 initialization failed");
  pdm1 = create_machine_pdm_stopped(1, PDM_MIC_1_DATA, PDM_MIC_1_CLK);
  if (!pdm1) panic("PDM1 initialization failed");
  if (!machine_pdm_start_pair(pdm0, pdm1)) panic("PDM clocks cannot be synchronized");
}

//---------------------------------------
//           LED and button
//---------------------------------------
void setup_led_and_button();
//---------------------------------------

usb_audio_sample pdm_to_usb_sample_convert(int16_t sample, uint32_t volume_db);

/*------------- MAIN -------------*/
int main(void)
{
  microphone_settings.sample_rate  = PDM_MIC_RATE_DEF;
  microphone_settings.resolution = CFG_TUD_AUDIO_FUNC_1_FORMAT_1_RESOLUTION_TX;
  microphone_settings.blink_interval_ms = BLINK_NOT_MOUNTED;

  setup_led_and_button();
  
  usb_microphone_set_mute_set_handler(usb_microphone_mute_handler);
  usb_microphone_set_volume_set_handler(usb_microphone_volume_handler);
  usb_microphone_set_current_sample_rate_set_handler(usb_microphone_current_sample_rate_handler);
  usb_microphone_set_current_resolution_set_handler(usb_microphone_current_resolution_handler);
  usb_microphone_set_current_status_set_handler(usb_microphone_current_status_set_handler);

  for(int i=0; i<(CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_TX + 1); i++)
  {
    microphone_settings.volume[i] = DEFAULT_VOLUME;
    microphone_settings.mute[i] = 0;
    microphone_settings.volume_db[i] = vol_to_db_convert(microphone_settings.mute[i], microphone_settings.volume[i]);
  }

  for(int i=0; i<(CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_TX); i++) {
    microphone_settings.volume_mul_db[i] = (uint32_t)microphone_settings.volume_db[0]
      * microphone_settings.volume_db[i+1];
  }

  blink_queue = xQueueCreate(1, sizeof(uint32_t));
  if (!blink_queue) panic("Microphone queue allocation failed");
  xQueueOverwrite(blink_queue, &microphone_settings.blink_interval_ms);

  if (xTaskCreate(usb_audio_thread, "usb_audio", 1024, NULL, 3, &audio_task_handle) != pdPASS ||
      xTaskCreate(button_task, "button", 256, NULL, 2, NULL) != pdPASS ||
      xTaskCreate(led_blinking_task, "led", 256, NULL, 1, NULL) != pdPASS) {
    panic("FreeRTOS task creation failed");
  }
  vTaskStartScheduler();
  panic("FreeRTOS scheduler returned");
}

// Keep all TinyUSB calls and PDM consumption in one task. The DMA IRQs
// continue filling the capture rings independently of the scheduler.
static void usb_audio_thread(void *arg)
{
  (void)arg;
  usb_microphone_init();
  refresh_pdm_connections();
  for (;;) {
    usb_microphone_task();
    // Count button presses, not stale mute values; the USB task owns the state.
    if (ulTaskNotifyTake(pdTRUE, 0) & 1u)
        usb_microphone_toggle_mute();
    for (unsigned i = 0; i < AUDIO_DRAIN_MAX_BLOCKS; ++i) {
      if (!microphone_capture_task()) break;
    }
    vTaskDelay(1);
  }
}


//---------------------------------------
//           LED and button
//---------------------------------------
void setup_led_and_button(){
  gpio_init(LED_RED_PIN);
  gpio_set_dir(LED_RED_PIN, GPIO_OUT);
  gpio_put(LED_RED_PIN, false);

  gpio_init(BTN_MUTE_PIN);
  gpio_set_dir(BTN_MUTE_PIN, GPIO_IN);

  // Default matches the previous rising-edge button configuration.
#if BTN_MUTE_ACTIVE_HIGH
  gpio_pull_down(BTN_MUTE_PIN);
#else
  gpio_pull_up(BTN_MUTE_PIN);
#endif
}
//---------------------------------------


//-------------------------
// callback functions
//-------------------------

void usb_microphone_mute_handler(int8_t bChannelNumber, int8_t mute_in)
{
  microphone_settings.mute[bChannelNumber] = mute_in;
  // Red LED indicates master or any individual channel mute.
  gpio_put(LED_RED_PIN, usb_microphone_is_muted());
  microphone_settings.volume_db[bChannelNumber] = vol_to_db_convert(microphone_settings.mute[bChannelNumber], microphone_settings.volume[bChannelNumber]);

  for(int i=0; i<(CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_TX); i++) {
    microphone_settings.volume_mul_db[i] = (uint32_t)microphone_settings.volume_db[0]
      * microphone_settings.volume_db[i+1];
  }
}

void usb_microphone_volume_handler(int8_t bChannelNumber, int16_t volume_in)
{
  microphone_settings.volume[bChannelNumber] = volume_in / 256;
  microphone_settings.volume_db[bChannelNumber] = vol_to_db_convert(microphone_settings.mute[bChannelNumber], microphone_settings.volume[bChannelNumber]);

  for(int i=0; i<(CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_TX); i++) {
    microphone_settings.volume_mul_db[i] = (uint32_t)microphone_settings.volume_db[0]
      * microphone_settings.volume_db[i+1];
  }
}

void usb_microphone_current_sample_rate_handler(uint32_t current_sample_rate_in)
{
  microphone_settings.sample_rate = current_sample_rate_in;
  //refresh_pdm_connections();
}

void usb_microphone_current_resolution_handler(uint8_t current_resolution_in)
{
  microphone_settings.resolution = current_resolution_in;
  //refresh_pdm_connections();
}

void usb_microphone_current_status_set_handler(uint32_t blink_interval_ms_in)
{
  microphone_settings.blink_interval_ms = blink_interval_ms_in;
  xQueueOverwrite(blink_queue, &blink_interval_ms_in);
}

static bool microphone_capture_task(void)
{
    // Read complete 1-ms blocks from the capture clock, even when USB is idle.
    if (ringbuf_available_data(&pdm0->ring_buffer) < pdm0->raw_buffer_size) return false;
    if (ringbuf_available_data(&pdm1->ring_buffer) < pdm1->raw_buffer_size) return false;
    if (machine_pdm_read_stream(pdm0, sample_buffer_l, SAMPLE_BUFFER_SIZE) != SAMPLE_BUFFER_SIZE) return false;
    if (machine_pdm_read_stream(pdm1, sample_buffer_r, SAMPLE_BUFFER_SIZE) != SAMPLE_BUFFER_SIZE) return false;
    if (!usb_microphone_streaming()) return true;
    if (tu_fifo_remaining(tud_audio_get_ep_in_ff()) < sizeof(usb_dummy_buffer)) {
        ++usb_capture_dropped_blocks;
        return true;
    }
    for (unsigned i = 0; i < SAMPLE_BUFFER_SIZE; ++i) {
        usb_dummy_buffer[i * 2] = (microphone_settings.mute[0] || microphone_settings.mute[1]) ? 0 : pdm_to_usb_sample_convert(sample_buffer_l[i], microphone_settings.volume_mul_db[0]);
        usb_dummy_buffer[i * 2 + 1] = (microphone_settings.mute[0] || microphone_settings.mute[2]) ? 0 : pdm_to_usb_sample_convert(sample_buffer_r[i], microphone_settings.volume_mul_db[1]);
    }
    if (tud_audio_write(usb_dummy_buffer, sizeof(usb_dummy_buffer)) != sizeof(usb_dummy_buffer))
        ++usb_capture_dropped_blocks;
    return true;
}

usb_audio_sample pdm_to_usb_sample_convert(int16_t sample, uint32_t volume_db)
{
  #ifdef APPLY_VOLUME_FEATURE
    {
      int64_t sample_tmp = (int64_t)(sample) * (int64_t)volume_db;
      sample_tmp = sample_tmp>>(15+15);
      return (int16_t)sample_tmp;
      //return (int16_t)sample;
    }
  #else //APPLY_VOLUME_FEATURE
    {
      return (int16_t)(sample);
    }
  #endif //APPLY_VOLUME_FEATURE
}

//--------------------------------------------------------------------+
// USB STATUS LED TASK
//--------------------------------------------------------------------+
static void led_blinking_task(void *arg)
{
  (void)arg;
  uint32_t state = BLINK_NOT_MOUNTED;
  bool phase = true;
  for (;;) {
    board_led_write(state == BLINK_STREAMING || (state == BLINK_MOUNTED && phase));
    uint32_t next;
    // Wake immediately on a USB state change; only idle state blinks.
    TickType_t timeout = state == BLINK_MOUNTED ? pdMS_TO_TICKS(500) : portMAX_DELAY;
    if (xQueueReceive(blink_queue, &next, timeout) == pdPASS) {
      if (next != state) { state = next; phase = true; }
    } else {
      phase = !phase;
    }
  }
}

//--------------------------------------------------------------------+
// BUTTON TASK - software debounce, one toggle per press
//--------------------------------------------------------------------+
static bool button_pressed(void)
{
  return gpio_get(BTN_MUTE_PIN) == (BTN_MUTE_ACTIVE_HIGH != 0);
}

static void button_task(void *arg)
{
  (void)arg;
  bool stable = button_pressed();
  bool candidate = stable;
  unsigned consecutive = 0;

  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(BUTTON_POLL_MS));
    const bool pressed = button_pressed();
    if (pressed != candidate) {
      candidate = pressed;
      consecutive = 1;
    } else if (consecutive < BUTTON_DEBOUNCE_SAMPLES) {
      ++consecutive;
    }

    if (consecutive >= BUTTON_DEBOUNCE_SAMPLES && candidate != stable) {
      stable = candidate;
      if (stable) {
        xTaskNotifyGive(audio_task_handle);
      }
    }
  }
}
