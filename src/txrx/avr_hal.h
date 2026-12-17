#ifndef CSSTV_AVR_HAL_MAP_H
#define CSSTV_AVR_HAL_MAP_H

#include <avr/io.h>
#include <avr/interrupt.h>

/* =========================================================================
 * Register and peripheral mapping for AVR microcontrollers
 * ========================================================================= */

#if defined(__AVR_ATmega328P__) || defined(__AVR_ATmega328__)
    /* ATmega328P (Arduino Uno / Nano) */
    /* ADC RX Mapping: ADC0 (PC0 / A0), triggered by Timer1 Compare Match B */
    #define CSSTV_AVR_ADC_DEFAULT_CH        0
    #define CSSTV_AVR_ADC_DIDR_REG          DIDR0
    #define CSSTV_AVR_ADC_MUX_MASK          0x0F
    #define CSSTV_AVR_ADCSRB_TRIG_BITS      (_BV(ADTS2) | _BV(ADTS0))

    /* PWM TX Mapping: OC2A on PB3 (Arduino Digital Pin 11) */
    #define CSSTV_AVR_PWM_DDR               DDRB
    #define CSSTV_AVR_PWM_PIN               PB3
    #define CSSTV_AVR_PWM_TCCRA_REG         TCCR2A
    #define CSSTV_AVR_PWM_TCCRB_REG         TCCR2B
    #define CSSTV_AVR_PWM_OCR_REG           OCR2A
    #define CSSTV_AVR_PWM_COM_BITS          _BV(COM2A1)
    #define CSSTV_AVR_PWM_WGM_A_BITS        (_BV(WGM21) | _BV(WGM20))
    /* No prescaling (62.5 kHz @ 16 MHz) */
    #define CSSTV_AVR_PWM_CS_BITS           _BV(CS20)

#elif defined(__AVR_ATmega2560__)
    /* ATmega2560 (Arduino Mega) */
    /* ADC RX Mapping: ADC0 (PF0 / A0), triggered by Timer1 Compare Match B */
    #define CSSTV_AVR_ADC_DEFAULT_CH        0
    #define CSSTV_AVR_ADC_DIDR_REG          DIDR0
    #define CSSTV_AVR_ADC_MUX_MASK          0x1F
    #define CSSTV_AVR_ADCSRB_TRIG_BITS      (_BV(ADTS2) | _BV(ADTS0))

    /* PWM TX Mapping: OC2A on PB4 (Arduino Digital Pin 10) */
    #define CSSTV_AVR_PWM_DDR               DDRB
    #define CSSTV_AVR_PWM_PIN               PB4
    #define CSSTV_AVR_PWM_TCCRA_REG         TCCR2A
    #define CSSTV_AVR_PWM_TCCRB_REG         TCCR2B
    #define CSSTV_AVR_PWM_OCR_REG           OCR2A
    #define CSSTV_AVR_PWM_COM_BITS          _BV(COM2A1)
    #define CSSTV_AVR_PWM_WGM_A_BITS        (_BV(WGM21) | _BV(WGM20))
    #define CSSTV_AVR_PWM_CS_BITS           _BV(CS20)

#elif defined(__AVR_ATmega32U4__)
    /* ATmega32U4 (Arduino Leonardo / Pro Micro) - lacks Timer2, uses Timer4 */
    /* ADC RX Mapping: ADC7 (PF7 / A0), triggered by Timer1 Compare Match B */
    #define CSSTV_AVR_ADC_DEFAULT_CH        7
    #define CSSTV_AVR_ADC_DIDR_REG          DIDR0
    #define CSSTV_AVR_ADC_MUX_MASK          0x1F
    #define CSSTV_AVR_ADCSRB_TRIG_BITS      (_BV(ADTS2) | _BV(ADTS0))

    /* PWM TX Mapping: OC4A on PC7 (Arduino Digital Pin 13) */
    #define CSSTV_AVR_PWM_DDR               DDRC
    #define CSSTV_AVR_PWM_PIN               PC7
    #define CSSTV_AVR_PWM_TCCRA_REG         TCCR4A
    #define CSSTV_AVR_PWM_TCCRB_REG         TCCR4B
    #define CSSTV_AVR_PWM_OCR_REG           OCR4A
    #define CSSTV_AVR_PWM_COM_BITS          _BV(COM4A1)
    #define CSSTV_AVR_PWM_WGM_A_BITS        _BV(PWM4A)
    #define CSSTV_AVR_PWM_CS_BITS           _BV(CS40)

/* Add additional AVR targets below (e.g., ATmega1284P, ATtiny84) */
#else
    #error "CSSTV: Unsupported AVR target. Please add register mapping in csstv_avr_hal_map.h"
#endif

#endif /* CSSTV_AVR_HAL_MAP_H */
