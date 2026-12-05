#ifndef BOARD_DEFINES__H
#define BOARD_DEFINES__H

#ifndef LED_RED_PIN
    #define LED_RED_PIN 10
#endif //LED_RED_PIN

#ifndef BTN_MUTE_PIN
    #define BTN_MUTE_PIN 13
#endif //BTN_MUTE_PIN

// Set to 0 for a button wired to GND (active low).
#ifndef BTN_MUTE_ACTIVE_HIGH
    #define BTN_MUTE_ACTIVE_HIGH 1
#endif

#endif //BOARD_DEFINES__H
