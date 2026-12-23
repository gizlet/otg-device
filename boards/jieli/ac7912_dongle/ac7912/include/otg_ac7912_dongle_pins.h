#ifndef OTG_AC7912_DONGLE_PINS_H
#define OTG_AC7912_DONGLE_PINS_H

/* Verified pin map for AC7912AB QFN68 dongle (AC7912-dongle-1217 schematic). */

/* Primary runtime USB 2.0 High-Speed controller wired to Type-C D-/D+. */
#define OTG_AC7912_DONGLE_USB_ID 1u /* HUSB (USB1), pins 28/29 */

/* Debug console UART2 TX on CON4 pin 2 (matches U-Boot UTTX=PB03). */
#define OTG_AC7912_DONGLE_DEBUG_UART_TX_PIN IO_PORTB_03
#define OTG_AC7912_DONGLE_DEBUG_UART_BAUD 1000000u

/* Blue status LED (LED2), active-HIGH via 10 kOhm series resistor. */
#define OTG_AC7912_DONGLE_LED_PIN IO_PORTC_10
#define OTG_AC7912_DONGLE_LED_ACTIVE_HIGH 1

/* User tactile button (K2), active-LOW with internal pull-up.
 * Also acts as U-Boot 8-second long-press reset (RESET=PB01_08_0). */
#define OTG_AC7912_DONGLE_BUTTON_PIN IO_PORTB_01
#define OTG_AC7912_DONGLE_BUTTON_ACTIVE_LOW 1

/* On-board analog MEMS microphone (MIC3, LMA2718T421-OA5-2):
 * differential input AC-coupled to PH9 (MIC1P) and PH8 (MIC1N). */
#define OTG_AC7912_DONGLE_MIC_ADC_CHANNEL LADC_CH_MIC1_P_N
#define OTG_AC7912_DONGLE_MIC_ADC_NUM 1u

#endif
