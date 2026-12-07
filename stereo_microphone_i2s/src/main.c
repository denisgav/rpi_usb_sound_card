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
#include <pico/stdlib.h>
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "usb_microphone.h"
#include "main.h"
#include "i2s/machine_i2s.h"
#include "volume_ctrl.h"
#include "ssd1306/ssd1306.h"

machine_i2s_obj_t *i2s0;
static ssd1306_t disp;
static QueueHandle_t status_queue;
static void status_thread(void *arg);
static void setup_ssd1306(void);
static void display_ssd1306_info(const microphone_settings_t *settings);
static i2s_32b_audio_sample capture_buffer[USB_MIC_SAMPLE_BUFFER_SIZE];
static uint8_t usb_buffer[USB_MIC_SAMPLE_BUFFER_SIZE * 2 * 3];
_Static_assert(I2S_MIC_BPS == 32, "INMP441 requires 32-bit I2S slots");
volatile uint32_t usb_capture_dropped_blocks;
#define I2S_CAPTURE_RING_BYTES 4096u
microphone_settings_t microphone_settings;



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

// Reconfigure only on a sample-rate change; I2S always uses 32-bit slots.
static void refresh_i2s_connections(void)
{
    if (i2s0 && i2s0->rate == (int32_t)microphone_settings.sample_rate) return;
    if (i2s0) {
        // Quiesce both chained RX channels before the shared library deinitializes them.
        pio_sm_set_enabled(i2s0->pio, i2s0->sm, false);
        for (unsigned i = 0; i < I2S_NUM_DMA_CHANNELS; ++i) {
            int ch = i2s0->dma_channel[i];
            dma_irqn_set_channel_enabled(i2s0->i2s_id, ch, false);
        }
        for (unsigned i = 0; i < I2S_NUM_DMA_CHANNELS; ++i) {
            int ch = i2s0->dma_channel[i];
            dma_channel_config cfg = dma_get_channel_config(ch);
            channel_config_set_chain_to(&cfg, ch);
            dma_channel_set_config(ch, &cfg, false);
        }
        for (unsigned i = 0; i < I2S_NUM_DMA_CHANNELS; ++i) {
            int ch = i2s0->dma_channel[i];
            dma_channel_abort(ch);
            dma_irqn_acknowledge_channel(i2s0->i2s_id, ch);
        }
    }
    microphone_settings.samples_in_i2s_frame_min = microphone_settings.sample_rate / 1000;
    microphone_settings.samples_in_i2s_frame_max = microphone_settings.samples_in_i2s_frame_min;
    i2s0 = create_machine_i2s(0, I2S_MIC_SCK, I2S_MIC_WS, I2S_MIC_SD, RX, I2S_MIC_BPS,
                              I2S_CAPTURE_RING_BYTES, microphone_settings.sample_rate);
    if (!i2s0) panic("I2S microphone initialization failed");
    gpio_pull_down(I2S_MIC_SD); // INMP441 releases SD after its 24 significant bits.
}

//---------------------------------------
//           LED and button
//---------------------------------------
void setup_led_and_button();
//---------------------------------------



/*------------- MAIN -------------*/
int main(void)
{
  microphone_settings.sample_rate  = I2S_MIC_RATE_DEF;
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
  status_queue = xQueueCreate(1, sizeof(microphone_settings_t));
  if (!blink_queue || !status_queue) panic("Microphone queue allocation failed");
  xQueueOverwrite(blink_queue, &microphone_settings.blink_interval_ms);
  xQueueOverwrite(status_queue, &microphone_settings);

  if (xTaskCreate(usb_audio_thread, "usb_audio", 1024, NULL, 4, &audio_task_handle) != pdPASS ||
      xTaskCreate(button_task, "button", 256, NULL, 3, NULL) != pdPASS ||
      xTaskCreate(led_blinking_task, "led", 256, NULL, 2, NULL) != pdPASS ||
      xTaskCreate(status_thread, "status", 768, NULL, 1, NULL) != pdPASS) {
    panic("FreeRTOS task creation failed");
  }
  vTaskStartScheduler();
  panic("FreeRTOS scheduler returned");
}

// Keep all TinyUSB calls and I2S consumption in one task. The DMA IRQs
// continue filling the capture rings independently of the scheduler.
static void usb_audio_thread(void *arg)
{
  (void)arg;
  usb_microphone_init();
  refresh_i2s_connections();
  for (;;) {
    usb_microphone_task();
    // Count button presses, not stale mute values; the USB task owns the state.
    if (ulTaskNotifyTake(pdTRUE, 0) & 1u)
        usb_microphone_toggle_mute();
    if (microphone_settings.status_updated) {
        microphone_settings.status_updated = false;
        xQueueOverwrite(status_queue, &microphone_settings);
    }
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
  microphone_settings.status_updated = true;
}

void usb_microphone_volume_handler(int8_t bChannelNumber, int16_t volume_in)
{
  microphone_settings.volume[bChannelNumber] = volume_in / 256;
  microphone_settings.volume_db[bChannelNumber] = vol_to_db_convert(microphone_settings.mute[bChannelNumber], microphone_settings.volume[bChannelNumber]);

  for(int i=0; i<(CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_TX); i++) {
    microphone_settings.volume_mul_db[i] = (uint32_t)microphone_settings.volume_db[0]
      * microphone_settings.volume_db[i+1];
  }
  microphone_settings.status_updated = true;
}

void usb_microphone_current_sample_rate_handler(uint32_t rate)
{
    microphone_settings.sample_rate = rate;
    refresh_i2s_connections();
    tud_audio_clear_ep_in_ff();
    microphone_settings.status_updated = true;
}

void usb_microphone_current_resolution_handler(uint8_t resolution)
{
    microphone_settings.resolution = resolution;
    tud_audio_clear_ep_in_ff();
    microphone_settings.status_updated = true;
}

void usb_microphone_current_status_set_handler(uint32_t interval)
{
    microphone_settings.blink_interval_ms = interval;
    xQueueOverwrite(blink_queue, &interval);
    microphone_settings.status_updated = true;
}

// PIO captures MSB-first into 32-bit words. INMP441 provides the upper
// 24 bits; the lower eight are not audio. Discard them before applying gain.
static int32_t convert_sample(int32_t raw, uint32_t gain)
{
    int32_t pcm24 = raw >> 8;
#ifdef APPLY_VOLUME_FEATURE
    int64_t scaled = ((int64_t)pcm24 * gain) >> 30;
    if (scaled > 8388607) scaled = 8388607;
    if (scaled < -8388608) scaled = -8388608;
    return (int32_t)scaled;
#else
    (void)gain;
    return pcm24;
#endif
}

static bool microphone_capture_task(void)
{
    const unsigned frames = microphone_settings.samples_in_i2s_frame_min;
    const unsigned input_bytes = frames * sizeof(capture_buffer[0]);
    if (!i2s0 || !frames || frames > USB_MIC_SAMPLE_BUFFER_SIZE || ringbuf_available_data(&i2s0->ring_buffer) < input_bytes) return false;
    if (machine_i2s_read_stream(i2s0, capture_buffer, input_bytes) != (int)input_bytes) return false;
    if (!usb_microphone_streaming()) return true;
    const unsigned bytes_per_sample = microphone_settings.resolution == 24 ? 3u : 2u;
    const unsigned output_bytes = frames * 2u * bytes_per_sample;
    if (tu_fifo_remaining(tud_audio_get_ep_in_ff()) < output_bytes) {
        ++usb_capture_dropped_blocks;
        return true;
    }
    unsigned pos = 0;
    for (unsigned i = 0; i < frames; ++i) {
        int32_t channels[2] = {capture_buffer[i].left, capture_buffer[i].right};
        for (unsigned ch = 0; ch < 2; ++ch) {
            int32_t sample = (microphone_settings.mute[0] || microphone_settings.mute[ch + 1])
                ? 0 : convert_sample(channels[ch], microphone_settings.volume_mul_db[ch]);
            sample = sample << FORMAT_24B_TO_24B_SHIFT_VAL;
            uint32_t word = (uint32_t)(bytes_per_sample == 2 ? sample >> 8 : sample);
            usb_buffer[pos++] = (uint8_t)word;
            usb_buffer[pos++] = (uint8_t)(word >> 8);
            if (bytes_per_sample == 3) 
              usb_buffer[pos++] = (uint8_t)(word >> 16);
        }
    }
    if (tud_audio_write(usb_buffer, output_bytes) != output_bytes) ++usb_capture_dropped_blocks;
    return true;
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

static void setup_ssd1306(void){
  i2c_init(I2C_SSD1306_INST, 400000);
  gpio_set_function(I2C_SSD1306_SDA, GPIO_FUNC_I2C);
  gpio_set_function(I2C_SSD1306_SCL, GPIO_FUNC_I2C);
  gpio_pull_up(I2C_SSD1306_SDA);
  gpio_pull_up(I2C_SSD1306_SCL);

  disp.external_vcc=false;
  ssd1306_init(&disp, I2C_SSD1306_WIDTH, I2C_SSD1306_HEIGHT, I2C_SSD1306_ADDR, I2C_SSD1306_INST);
  ssd1306_clear(&disp);

  ssd1306_draw_string(&disp, 4, 0, 1, "Raspberry pi pico");
  ssd1306_draw_string(&disp, 4, 16, 1, "USB UAC1 microphone");
  ssd1306_show(&disp);
}


static void display_ssd1306_info(const microphone_settings_t *settings) {
  char fmt_tmp_str[20] = "";

  ssd1306_clear(&disp);

  switch (settings->blink_interval_ms) {
    case BLINK_NOT_MOUNTED: {
      ssd1306_draw_string(&disp, 4, 0, 1, "Mic not mounted");
      break;
    }
    case BLINK_SUSPENDED: {
      ssd1306_draw_string(&disp, 4, 0, 1, "Mic suspended");
      break;
    }
    case BLINK_MOUNTED: {
      ssd1306_draw_string(&disp, 4, 0, 1, "Mic mounted");
      break;
    }
    case BLINK_STREAMING: {
      char spk_streaming_str[20] = "Mic stream: ";
      memset(fmt_tmp_str, 0x0, sizeof(fmt_tmp_str));

      itoa(settings->resolution, fmt_tmp_str, 10);
      strcat(spk_streaming_str, fmt_tmp_str);
      strcat(spk_streaming_str, " bit");

      ssd1306_draw_string(&disp, 4, 0, 1, spk_streaming_str);
      break;
    }
    default: {
      ssd1306_draw_string(&disp, 4, 0, 1, "Mic unknown");
      break;
    }
  }

  

  {
    char freq_str[20] = "Freq: ";

    memset(fmt_tmp_str, 0x0, sizeof(fmt_tmp_str));

    itoa((settings->sample_rate), fmt_tmp_str, 10);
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
    itoa((settings->volume[0]),
        fmt_tmp_str, 10);
    strcat(vol_m_str, fmt_tmp_str);

    memset(fmt_tmp_str, 0x0, sizeof(fmt_tmp_str));
    itoa((settings->volume[1]),
        fmt_tmp_str, 10);
    strcat(vol_l_str, fmt_tmp_str);

    memset(fmt_tmp_str, 0x0, sizeof(fmt_tmp_str));
    itoa((settings->volume[2]),
        fmt_tmp_str, 10);
    strcat(vol_r_str, fmt_tmp_str);

    ssd1306_draw_string(&disp, 4, 24, 1, vol_m_str);
    ssd1306_draw_string(&disp, 4, 32, 1, vol_l_str);
    ssd1306_draw_string(&disp, 4, 40, 1, vol_r_str);

    strcat(mute_m_str, (settings->mute[0] ? "T" : "F"));
    strcat(mute_l_str, (settings->mute[1] ? "T" : "F"));
    strcat(mute_r_str, (settings->mute[2] ? "T" : "F"));

    ssd1306_draw_string(&disp, 68, 24, 1, mute_m_str);
    ssd1306_draw_string(&disp, 68, 32, 1, mute_l_str);
    ssd1306_draw_string(&disp, 68, 40, 1, mute_r_str);
  }
  ssd1306_show(&disp);
}


static void status_thread(void *arg)
{
    (void)arg;
    setup_ssd1306();
    microphone_settings_t snapshot;
    for (;;) {
        if (xQueueReceive(status_queue, &snapshot, portMAX_DELAY) == pdPASS)
            display_ssd1306_info(&snapshot);
    }
}
