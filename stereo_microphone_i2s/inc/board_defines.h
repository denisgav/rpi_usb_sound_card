#ifndef BOARD_DEFINES__H
#define BOARD_DEFINES__H

#ifndef LED_RED_PIN
    #define LED_RED_PIN 10
#endif //LED_RED_PIN

#ifndef BTN_MUTE_PIN
    #define BTN_MUTE_PIN 13
#endif //BTN_MUTE_PIN

#ifndef BTN_MUTE_ACTIVE_HIGH
#define BTN_MUTE_ACTIVE_HIGH 1
#endif

#define LED_PINS {LED_WHITE_PIN, LED_YELLOW_PIN, LED_GREEN_PIN}
#define NUM_OF_LEDS 3


#endif //BOARD_DEFINES__H
