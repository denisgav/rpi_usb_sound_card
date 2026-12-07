/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2020 Jerzy Kasenberg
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

#include <stdio.h>
#include <string.h>
#include <limits.h>

// Set to 1 for bit-transparent playback (ignores software volume/mute).
#define AUDIO_BYPASS_GAIN 0

#include <pico/stdlib.h>
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
static QueueHandle_t blink_queue;

#include "usb_speaker.h"

#include "main.h"

#include "i2s/machine_i2s.h"
#include "volume_ctrl.h"

#include "ssd1306/ssd1306.h"

// Pointer to I2S handler
machine_i2s_obj_t* speaker_i2s0 = NULL;

speaker_settings_t speaker_settings;

// Buffer for speaker data
//i2s_32b_audio_sample spk_i2s_buffer[SAMPLE_BUFFER_SIZE];
i2s_32b_audio_sample spk_32b_i2s_buffer[SAMPLE_BUFFER_SIZE];
i2s_16b_audio_sample spk_16b_i2s_buffer[SAMPLE_BUFFER_SIZE];
uint8_t spk_buf[CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX];

void led_blinking_task(void);
void status_update_task(void);

int32_t usb_to_i2s_32b_sample_convert(int32_t sample, uint32_t volume_db);

int16_t usb_to_i2s_16b_sample_convert(int16_t sample, uint32_t volume_db);

void refresh_i2s_connections()
{
  speaker_settings.samples_in_i2s_frame_min = (speaker_settings.sample_rate)    /1000;
  speaker_settings.samples_in_i2s_frame_max = (speaker_settings.sample_rate+999)/1000;

  speaker_i2s0 = create_machine_i2s(0, I2S_SPK_SCK, I2S_SPK_WS, I2S_SPK_SD, TX, 
    ((speaker_settings.resolution == 16) ? 16 : 32), /*ringbuf_len*/SIZEOF_DMA_BUFFER_IN_BYTES, speaker_settings.sample_rate);
  
  // update_pio_frequency(speaker_i2s0, speaker_settings.usb_sample_rate);
}


void usb_speaker_mute_handler(int8_t bChannelNumber, int8_t mute_in);
void usb_speaker_volume_handler(int8_t bChannelNumber, int16_t volume_in);
void usb_speaker_current_sample_rate_handler(uint32_t current_sample_rate_in);
void usb_speaker_current_resolution_handler(uint8_t current_resolution_in);
void usb_speaker_current_status_set_handler(uint32_t blink_interval_ms_in);

void usb_speaker_tud_audio_rx_done_pre_read_handler(uint8_t rhport, uint16_t n_bytes_received, uint8_t func_id, uint8_t ep_out, uint8_t cur_alt_setting);


//---------------------------------------
//           SSD1306
//---------------------------------------
ssd1306_t disp;
void setup_ssd1306();
static void display_ssd1306_info(const speaker_settings_t *snapshot);
static void usb_audio_thread(void *arg);
static void led_thread(void *arg);
static void status_thread(void *arg);
//---------------------------------------

/*------------- MAIN -------------*/
int main(void)
{
  speaker_settings.sample_rate  = I2S_SPK_RATE_DEF;
  speaker_settings.resolution = CFG_TUD_AUDIO_FUNC_1_FORMAT_1_RESOLUTION_RX;
  speaker_settings.blink_interval_ms = BLINK_NOT_MOUNTED;
  speaker_settings.status_updated = false;

  setup_ssd1306();
  
  usb_speaker_set_mute_set_handler(usb_speaker_mute_handler);
  usb_speaker_set_volume_set_handler(usb_speaker_volume_handler);
  usb_speaker_set_current_sample_rate_set_handler(usb_speaker_current_sample_rate_handler);
  usb_speaker_set_current_resolution_set_handler(usb_speaker_current_resolution_handler);
  usb_speaker_set_current_status_set_handler(usb_speaker_current_status_set_handler);
  
  // Audio will b processed in infinite loop
  // Not in ISR
  // usb_speaker_set_tud_audio_rx_done_pre_read_set_handler(usb_speaker_tud_audio_rx_done_pre_read_handler);
  

  for(int i=0; i<(CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX + 1); i++) {
    speaker_settings.volume[i] = DEFAULT_VOLUME;
    speaker_settings.mute[i] = 0;
    speaker_settings.volume_db[i] = vol_to_db_convert_enc(speaker_settings.mute[i], speaker_settings.volume[i]);
  }

  for(int i=0; i<(CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX); i++) {
    speaker_settings.volume_mul_db[i] = (uint32_t)speaker_settings.volume_db[0]
      * (uint32_t)speaker_settings.volume_db[i+1];
  }

  blink_queue = xQueueCreate(1, sizeof(uint32_t));
  if (!blink_queue) panic("LED queue allocation failed");
  // Create tasks before starting the scheduler. USB initialization runs in
  // its owner task, after the scheduler is active (USB IRQ uses RTOS APIs).
  if (xTaskCreate(usb_audio_thread, "usb_audio", 1024, NULL, 3, NULL) != pdPASS ||
      xTaskCreate(led_thread, "led", 256, NULL, 2, NULL) != pdPASS ||
      xTaskCreate(status_thread, "status", 768, NULL, 1, NULL) != pdPASS) {
    panic("FreeRTOS task creation failed");
  }
  vTaskStartScheduler();
  panic("FreeRTOS scheduler returned");
}

// One owner for TinyUSB, speaker settings writes, and I2S reconfiguration.
static void usb_audio_thread(void *arg)
{
  (void)arg;
  usb_speaker_init();
  refresh_i2s_connections();
  for (;;) {
    usb_speaker_task();
    usb_speaker_tud_audio_rx_done_pre_read_handler(0, tud_audio_available(), 0, 0, 0);
    // A bounded wait lets the lower-priority tasks run, even with no USB events.
    vTaskDelay(1);
  }
}

static void led_thread(void *arg)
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

static void status_thread(void *arg)
{
  (void)arg;
  for (;;) {
    status_update_task();
    vTaskDelay(pdMS_TO_TICKS(500));
  }
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
  (void)task;
  (void)name;
  panic("FreeRTOS stack overflow");
}

void vApplicationMallocFailedHook(void)
{
  panic("FreeRTOS heap exhausted");
}

//-------------------------
// SSD1306 functions
//-------------------------
void setup_ssd1306(){
  i2c_init(I2C_SSD1306_INST, 400000);
  gpio_set_function(I2C_SSD1306_SDA, GPIO_FUNC_I2C);
  gpio_set_function(I2C_SSD1306_SCL, GPIO_FUNC_I2C);
  gpio_pull_up(I2C_SSD1306_SDA);
  gpio_pull_up(I2C_SSD1306_SCL);

  disp.external_vcc=false;
  ssd1306_init(&disp, I2C_SSD1306_WIDTH, I2C_SSD1306_HEIGHT, I2C_SSD1306_ADDR, I2C_SSD1306_INST);
  ssd1306_clear(&disp);

  ssd1306_draw_string(&disp, 4, 16, 1, "Raspberry pi pico");
  ssd1306_draw_string(&disp, 8, 32, 1, "USB UAC1 speaker");
  ssd1306_show(&disp);
}
//-------------------------

//-------------------------

//-------------------------
// callback functions
//-------------------------


void usb_speaker_mute_handler(int8_t bChannelNumber, int8_t mute_in)
{
  speaker_settings.mute[bChannelNumber] = mute_in;
  speaker_settings.volume_db[bChannelNumber] = vol_to_db_convert_enc(speaker_settings.mute[bChannelNumber], speaker_settings.volume[bChannelNumber]);

  for(int i=0; i<(CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX); i++) {
    speaker_settings.volume_mul_db[i] = (uint32_t)speaker_settings.volume_db[0]
      * (uint32_t)speaker_settings.volume_db[i+1];
  }

  speaker_settings.status_updated = true;
}

void usb_speaker_volume_handler(int8_t bChannelNumber, int16_t volume_in)
{
  speaker_settings.volume[bChannelNumber] = volume_in;
  speaker_settings.volume_db[bChannelNumber] = vol_to_db_convert_enc(speaker_settings.mute[bChannelNumber], speaker_settings.volume[bChannelNumber]);

  for(int i=0; i<(CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX); i++) {
    speaker_settings.volume_mul_db[i] = (uint32_t)speaker_settings.volume_db[0]
      * (uint32_t)speaker_settings.volume_db[i+1];
  }

  speaker_settings.status_updated = true;
}

void usb_speaker_current_sample_rate_handler(uint32_t current_sample_rate_in)
{
  if (speaker_settings.sample_rate == current_sample_rate_in) return;
  speaker_settings.sample_rate = current_sample_rate_in;
  refresh_i2s_connections();
  speaker_settings.status_updated = true;
}

void usb_speaker_current_resolution_handler(uint8_t current_resolution_in)
{
  if (speaker_settings.resolution == current_resolution_in) return;
  bool slot_changed = (speaker_settings.resolution == 16) != (current_resolution_in == 16);
  speaker_settings.resolution = current_resolution_in;
  if (slot_changed) refresh_i2s_connections();
  speaker_settings.status_updated = true;
}

void usb_speaker_current_status_set_handler(uint32_t blink_interval_ms_in)
{
  speaker_settings.blink_interval_ms = blink_interval_ms_in;
  xQueueOverwrite(blink_queue, &blink_interval_ms_in);
  speaker_settings.status_updated = true;
}

void usb_speaker_tud_audio_rx_done_pre_read_handler(uint8_t rhport, uint16_t n_bytes_received, uint8_t func_id, uint8_t ep_out, uint8_t cur_alt_setting)
{
  uint32_t volume_db_left = speaker_settings.volume_mul_db[0];
  uint32_t volume_db_right = speaker_settings.volume_mul_db[1];

  if(speaker_i2s0 && (speaker_settings.blink_interval_ms == BLINK_STREAMING)){
    // Speaker data size received in the last frame
    const uint16_t frame_bytes = speaker_settings.resolution == 16 ? 4u :
                                 speaker_settings.resolution == 24 ? 6u : 8u;
    // Leave audio in TinyUSB until the downstream ring can accept it.
    const uint32_t output_frame_bytes = speaker_settings.resolution == 16 ? 4u : 8u;
    const uint32_t free_frames = ringbuf_available_space(&speaker_i2s0->ring_buffer) / output_frame_bytes;
    uint16_t to_read = n_bytes_received;
    if (to_read > free_frames * frame_bytes)
      to_read = free_frames * frame_bytes;
    if (to_read > SAMPLE_BUFFER_SIZE * frame_bytes)
      to_read = SAMPLE_BUFFER_SIZE * frame_bytes;
    to_read -= to_read % frame_bytes;
    if (!to_read) return;
    uint16_t usb_spk_data_size = tud_audio_read(spk_buf, to_read);
    uint16_t usb_sample_count = 0;

    if (speaker_settings.resolution == 16)
    {
      
      usb_sample_count = usb_spk_data_size/4; // 4 bytes per sample 2b left, 2b right

      if(usb_sample_count > 0){
        for (int i = 0; i < usb_sample_count; i++) {
          int16_t left, right;
          memcpy(&left, spk_buf + i*4, 2);
          memcpy(&right, spk_buf + i*4 + 2, 2);

          left = usb_to_i2s_16b_sample_convert(left, volume_db_left);
          right = usb_to_i2s_16b_sample_convert(right, volume_db_right);

          spk_16b_i2s_buffer[i].left  = left;
          spk_16b_i2s_buffer[i].right = right;
        }
        machine_i2s_write_stream(speaker_i2s0, (void*)&spk_16b_i2s_buffer[0], usb_sample_count*4);
      }
    }
    else 
    {
      usb_sample_count = usb_spk_data_size/frame_bytes;

      if(usb_sample_count > 0){
        for (int i = 0; i < usb_sample_count; i++) {
          int32_t left, right;
          const uint8_t *p = spk_buf + i * frame_bytes;
          if (frame_bytes == 6) {
            // Left-align packed signed PCM in 32-bit I2S words.
            uint32_t l = ((uint32_t)p[0] << 8) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 24);
            uint32_t r = ((uint32_t)p[3] << 8) | ((uint32_t)p[4] << 16) | ((uint32_t)p[5] << 24);
            memcpy(&left, &l, 4);
            memcpy(&right, &r, 4);
          } else {
            memcpy(&left, p, 4);
            memcpy(&right, p + 4, 4);
          }

          left = usb_to_i2s_32b_sample_convert(left, volume_db_left);
          right = usb_to_i2s_32b_sample_convert(right, volume_db_right);

          spk_32b_i2s_buffer[i].left  = left;
          spk_32b_i2s_buffer[i].right = right;
        }
        machine_i2s_write_stream(speaker_i2s0, (void*)&spk_32b_i2s_buffer[0], usb_sample_count*8);
      }
    }
  }
}


int32_t usb_to_i2s_32b_sample_convert(int32_t sample, uint32_t volume_db)
{
  if (AUDIO_BYPASS_GAIN) return sample;
  // Limit combined Q30 gain to unity to avoid digital clipping.
  if (volume_db > (1u << 30)) volume_db = 1u << 30;
  int64_t sample_tmp = ((int64_t)sample * (int64_t)volume_db) >> 30;
  if (sample_tmp > INT32_MAX) return INT32_MAX;
  if (sample_tmp < INT32_MIN) return INT32_MIN;
  return (int32_t)sample_tmp;
}

int16_t usb_to_i2s_16b_sample_convert(int16_t sample, uint32_t volume_db)
{
  if (AUDIO_BYPASS_GAIN) return sample;
  // Limit combined Q30 gain to unity to avoid digital clipping.
  if (volume_db > (1u << 30)) volume_db = 1u << 30;
  int64_t sample_tmp = ((int64_t)sample * (int64_t)volume_db) >> 30;
  if (sample_tmp > INT16_MAX) return INT16_MAX;
  if (sample_tmp < INT16_MIN) return INT16_MIN;
  return (int16_t)sample_tmp;
}

//--------------------------------------------------------------------+
// BLINKING TASK
//--------------------------------------------------------------------+
void led_blinking_task(void)
{

}

//--------------------------------------------------------------------+
// STATUS UPDATE TASK
//--------------------------------------------------------------------+
void status_update_task(void)
{
  speaker_settings_t snapshot;
  bool updated;
  // The USB task is the sole writer and has higher priority. A short
  // critical section on this single-core scheduler makes copy+clear atomic.
  taskENTER_CRITICAL();
  updated = speaker_settings.status_updated;
  if (updated) {
    snapshot = speaker_settings;
    speaker_settings.status_updated = false;
  }
  taskEXIT_CRITICAL();
  if (updated) 
    display_ssd1306_info(&snapshot);
}

static void display_ssd1306_info(const speaker_settings_t *snapshot) {
  char fmt_tmp_str[20] = "";

  ssd1306_clear(&disp);

  switch (snapshot->blink_interval_ms) {
    case BLINK_NOT_MOUNTED: {
      ssd1306_draw_string(&disp, 4, 0, 1, "Spk not mounted");
      break;
    }
    case BLINK_SUSPENDED: {
      ssd1306_draw_string(&disp, 4, 0, 1, "Spk suspended");
      break;
    }
    case BLINK_MOUNTED: {
      ssd1306_draw_string(&disp, 4, 0, 1, "Spk mounted");
      break;
    }
    case BLINK_STREAMING: {
      char spk_streaming_str[20] = "Spk stream: ";
      memset(fmt_tmp_str, 0x0, sizeof(fmt_tmp_str));

      itoa(snapshot->resolution, fmt_tmp_str, 10);
      strcat(spk_streaming_str, fmt_tmp_str);
      strcat(spk_streaming_str, " bit");

      ssd1306_draw_string(&disp, 4, 0, 1, spk_streaming_str);
      break;
    }
    default: {
      ssd1306_draw_string(&disp, 4, 0, 1, "Spk unknown");
      break;
    }
  }

  {
    char freq_str[20] = "Freq: ";

    memset(fmt_tmp_str, 0x0, sizeof(fmt_tmp_str));

    itoa((snapshot->sample_rate), fmt_tmp_str, 10);
    strcat(freq_str, fmt_tmp_str);
    strcat(freq_str, " Hz");

    ssd1306_draw_string(&disp, 4, 16, 1, freq_str);
  }

  {
    char vol_m_str[20] = "Vol M:";
    char vol_l_str[20] = "Vol L:";
    char vol_r_str[20] = "Vol R:";

    char mute_m_str[20] = "Mute M:";
    char mute_l_str[20] = "Mute L:";
    char mute_r_str[20] = "Mute R:";

    memset(fmt_tmp_str, 0x0, sizeof(fmt_tmp_str));
    itoa((snapshot->volume[0] >> ENC_NUM_OF_FP_BITS),
        fmt_tmp_str, 10);
    strcat(vol_m_str, fmt_tmp_str);

    memset(fmt_tmp_str, 0x0, sizeof(fmt_tmp_str));
    itoa((snapshot->volume[1] >> ENC_NUM_OF_FP_BITS),
        fmt_tmp_str, 10);
    strcat(vol_l_str, fmt_tmp_str);

    memset(fmt_tmp_str, 0x0, sizeof(fmt_tmp_str));
    itoa((snapshot->volume[2] >> ENC_NUM_OF_FP_BITS),
        fmt_tmp_str, 10);
    strcat(vol_r_str, fmt_tmp_str);

    ssd1306_draw_string(&disp, 4, 24, 1, vol_m_str);
    ssd1306_draw_string(&disp, 4, 32, 1, vol_l_str);
    ssd1306_draw_string(&disp, 4, 40, 1, vol_r_str);

    strcat(mute_m_str, (snapshot->mute[0] ? "T" : "F"));
    strcat(mute_l_str, (snapshot->mute[1] ? "T" : "F"));
    strcat(mute_r_str, (snapshot->mute[2] ? "T" : "F"));

    ssd1306_draw_string(&disp, 68, 24, 1, mute_m_str);
    ssd1306_draw_string(&disp, 68, 32, 1, mute_l_str);
    ssd1306_draw_string(&disp, 68, 40, 1, mute_r_str);

  }
  ssd1306_show(&disp);
}
