# USB stereo microphone
UAC1 Full-Speed stereo microphone with FreeRTOS:
  * 24-bit packed PCM (3 bytes per sample) / 16-bit PCM
  * 16000 / 24000 / 32000 / 48000 Hz sample rates

## Hardware
 * RP2040 board
   * [Raspberry Pi Pico](https://www.raspberrypi.org/products/raspberry-pi-pico/)
 * Microphone
   * [inmp441]
 * LCD
   * SSD1306
 * Buttons
 * LEDs
   * Red
 * Resistors 

### Default Pinout

#### INMP441 Microphone

| Raspberry Pi Pico / RP2040 | inmp441 I2S microphone | Define name | 
| --- | --- | --- | 
| 3V3 | VDD | - |
| GND | GND | - |
| 14  | SD  | I2S_MIC_SD |
| GND | Mic#0 L/R | - |
| 3V3 | Mic#1 L/R | - |
| 16 | WS  | I2S_MIC_WS |
| 15 | SCK | I2S_MIC_SCK |

GPIO pins are configurable in API by updating defines.

#### LCD SSD1306
| Raspberry Pi Pico / RP2040 | SSD1306 | Define name | 
| --- | --- | --- |
| GND | GND | - | 
| 3V3 | VCC | - | 
| 3   | SCL   | I2C_SSD1306_SCL | 
| 2   | SDA   | I2C_SSD1306_SDA | 


#### LED
| Raspberry Pi Pico / RP2040 | LED color | Define name | 
| --- | --- | --- |
| 10 | RED  | LED_RED_PIN | 

#### BUTTON
| Raspberry Pi Pico / RP2040 | Button name | Define name | 
| --- | --- | --- |
| 13 | Mute  | BTN_MUTE_PIN | 
## Firmware operation

- USB alt 0 is idle; alt 1 is 16-bit stereo PCM; alt 2 is packed 24-bit stereo PCM.
- Both active alternates advertise all four discrete rates. UAC1 endpoint SET_CUR/GET_CUR uses three-byte little-endian Hz values. Default: 48000 Hz.
- I2S always uses two 32-bit slots (64 SCK pulses per stereo frame). The PIO RX program is unchanged. The converter uses the upper 24 bits of each captured word, applies gain/mute and truncates to 16 bits if required. This removes the old undocumented extra gain/shift; verify sample alignment on hardware.
- The I2S peripheral is recreated only for rate changes, not USB resolution changes. Both chained DMA channels are quiesced before recreation; USB TX FIFO is cleared when the rate or format changes.
- Single-core FreeRTOS uses the shared common/inc/FreeRTOSConfig.h: USB/capture priority 4, button priority 3 (5 ms sampling, four-sample debounce), LED priority 2 (vTaskDelay), OLED priority 1 (queue-driven snapshots). No polling of board_millis or application-level critical sections.
- Capture drains up to eight complete 1 ms blocks per task iteration; a 4096-byte I2S ring and 1176-byte USB TX FIFO provide buffering. Inspect usb_capture_dropped_blocks during continuous capture.
- GPIO assignments are unchanged; button defaults to active high. USB PID 0x4026 is for development and avoids the other examples' PIDs.

## Build and test

From the parent project, configure with your Pico SDK and FreeRTOS paths as before, then run `cmake --build build --target stereo_microphone_i2s -j`.

`python3 stereo_microphone_i2s/tests/host_test.py` from the project root tests extracted conversion, capture and rate-control routines using mocked hardware and native GCC. It does not replace ARM compilation or hardware testing. Test all eight Windows recording configurations and verify SCK = 64 * sample rate, left/right channel order, mute, OLED and rate switching. The original PIO alignment and actual USB packet pacing require hardware verification.
