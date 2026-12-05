#include "csstv_txrx_driver.h"


#if (defined(__AVR_ATmega328P__) || defined(__AVR_ATmega328__) || \
     defined(__AVR_ATmega2560__) || defined(__AVR_ATmega32U4__)) && \
    CSSTV_ENABLE_TXRX

#include "avr_hal.h"
#include <new>

#ifndef F_CPU
#define F_CPU 16000000UL
#endif

namespace csstv {

/*
 * AVR ADC RX Driver Implementation
 *
 * Uses Timer1 Compare Match B to hardware-trigger ADC conversions at an exact
 * sample rate, feeding a lock-free single-producer single-consumer ring buffer.
 *
 * Sizing note:
 * kAvrRxRingSize = 64 samples (128 bytes) keeps sizeof(AvrAdcRxDriver) around
 * ~144 bytes, fitting safely inside TxRxState::driver_state[256].
 */
static constexpr size_t kAvrRxRingSize = 64;
static constexpr size_t kAvrRxRingMask = kAvrRxRingSize - 1;

class AvrAdcRxDriver;

/* Global pointer required to route ISR(ADC_vect) to the active instance */
static AvrAdcRxDriver *g_active_avr_rx_driver = nullptr;

class AvrAdcRxDriver : public TxRxDriver
{
public:
    AvrAdcRxDriver()
        : initialized_(false),
          running_(false),
          sample_rate_(8000),
          adc_channel_(CSSTV_AVR_ADC_DEFAULT_CH),
          head_(0),
          tail_(0),
          overruns_(0)
    {
    }

    ~AvrAdcRxDriver() override
    {
        deinit();
    }

    csstv_status_t init(
        TxRxDirection direction,
        uint32_t sample_rate,
        uint32_t buffer_size) override
    {
        (void)buffer_size;

        if (direction != TxRxDirection::kRx)
        {
            return CSSTV_ERROR_UNSUPPORTED_MODE;
        }

        if (sample_rate == 0 || sample_rate > 16000)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        /* Only one hardware ADC instance can be active at a time */
        if (g_active_avr_rx_driver != nullptr && g_active_avr_rx_driver != this)
        {
            return CSSTV_ERROR_BUSY;
        }

        sample_rate_ = sample_rate;
        head_ = 0;
        tail_ = 0;
        overruns_ = 0;

        configure_adc();
        configure_timer1(sample_rate_);

        g_active_avr_rx_driver = this;
        initialized_ = true;

        return CSSTV_OK;
    }

    csstv_status_t start() override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_INITIALIZED;
        }

        if (running_)
        {
            return CSSTV_OK;
        }

        uint8_t sreg = SREG;
        cli();

        head_ = 0;
        tail_ = 0;
        overruns_ = 0;

        /* Clear pending timer and ADC interrupt flags */
        TIFR1 |= _BV(OCF1A) | _BV(OCF1B);
        ADCSRA |= _BV(ADIF);

        /* Enable ADC auto-trigger and conversion complete interrupt */
        ADCSRA |= _BV(ADATE) | _BV(ADIE);

        /* Start Timer1 with /8 prescaler */
        TCNT1 = 0;
        TCCR1B |= _BV(CS11);

        running_ = true;
        SREG = sreg;

        return CSSTV_OK;
    }

    csstv_status_t stop() override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_INITIALIZED;
        }

        uint8_t sreg = SREG;
        cli();

        /* Stop Timer1 by clearing clock select bits (CS12:0) */
        TCCR1B &= ~(_BV(CS12) | _BV(CS11) | _BV(CS10));

        /* Disable ADC interrupt and auto-trigger */
        ADCSRA &= ~(_BV(ADIE) | _BV(ADATE));

        running_ = false;
        SREG = sreg;

        return CSSTV_OK;
    }

    csstv_status_t write(
        const csstv_sample_t *samples,
        size_t count,
        size_t *written) override
    {
        (void)samples;
        (void)count;
        if (written != nullptr)
        {
            *written = 0;
        }

        return CSSTV_ERROR_UNSUPPORTED_MODE; /* RX only */
    }

    csstv_status_t read(
        csstv_sample_t *samples,
        size_t capacity,
        size_t *consumed) override
    {
        if (!initialized_ || !running_)
        {
            return CSSTV_ERROR_NOT_READY;
        }

        if (samples == nullptr || consumed == nullptr)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        size_t count = 0;
        uint8_t tail = tail_;

        while (count < capacity && tail != head_)
        {
            samples[count++] = ring_buffer_[tail];
            tail = (tail + 1) & kAvrRxRingMask;
        }

        tail_ = tail;
        *consumed = count;

        return CSSTV_OK;
    }

    bool is_running() const override
    {
        return running_;
    }

    size_t available() const override
    {
        uint8_t head = head_;
        uint8_t tail = tail_;
        return (head - tail) & kAvrRxRingMask;
    }

    void deinit() override
    {
        if (running_)
        {
            stop();
        }

        if (initialized_)
        {
            /* Shut down ADC peripheral to save power */
            ADCSRA = 0;
            ADCSRB = 0;

            if (g_active_avr_rx_driver == this)
            {
                g_active_avr_rx_driver = nullptr;
            }
            initialized_ = false;
        }
    }

    /* Invoked exclusively from ISR(ADC_vect) */
    inline void on_adc_sample_isr()
    {
        /* Clear Compare Match B flag so Timer1 can trigger the next conversion */
        TIFR1 |= _BV(OCF1B);

        /* Read 10-bit unsigned ADC value (0..1023) and scale to signed 16-bit (-32768..32704) */
        uint16_t raw = ADC;
        csstv_sample_t sample = static_cast<csstv_sample_t>((static_cast<int16_t>(raw) - 512) << 6);

        uint8_t next_head = (head_ + 1) & kAvrRxRingMask;
        if (next_head != tail_)
        {
            ring_buffer_[head_] = sample;
            head_ = next_head;
        }
        else
        {
            /* Ring buffer overrun: main loop is not calling read() fast enough */
            overruns_++;
        }
    }

private:
    void configure_adc()
    {
        /* Disable digital input buffer on the analog pin to reduce noise */
        if (adc_channel_ < 8)
        {
            CSSTV_AVR_ADC_DIDR_REG |= _BV(adc_channel_);
        }

        /* Select AVcc voltage reference (REFS0 = 1) and input channel */
        ADMUX = _BV(REFS0) | (adc_channel_ & CSSTV_AVR_ADC_MUX_MASK);

        /* Select auto-trigger source: Timer1 Compare Match B */
        ADCSRB = CSSTV_AVR_ADCSRB_TRIG_BITS;

        /* Enable ADC with /64 prescaler (16MHz / 64 = 250kHz ADC clock, ~52us per conversion) */
        ADCSRA = _BV(ADEN) | _BV(ADPS2) | _BV(ADPS1);
    }

    void configure_timer1(uint32_t sample_rate)
    {
        TCCR1A = 0;
        TCCR1B = _BV(WGM12); /* CTC mode (Clear Timer on Compare Match with OCR1A) */
        TIMSK1 = 0;          /* No timer interrupt needed; hardware triggers ADC directly */

        /* Calculate OCR1A top value for /8 prescaler */
        uint32_t ticks = (F_CPU / (8UL * sample_rate)) - 1;
        if (ticks > 65535UL)
        {
            ticks = 65535UL;
        }

        OCR1A = static_cast<uint16_t>(ticks);
        OCR1B = 0; /* Trigger ADC at the beginning of each timer period */
    }

    bool initialized_;
    bool running_;
    uint32_t sample_rate_;
    uint8_t adc_channel_;

    volatile uint8_t head_;
    volatile uint8_t tail_;
    volatile uint16_t overruns_;
    csstv_sample_t ring_buffer_[kAvrRxRingSize];
};

/* ADC Conversion Complete interrupt vector */
ISR(ADC_vect)
{
    if (g_active_avr_rx_driver != nullptr)
    {
        g_active_avr_rx_driver->on_adc_sample_isr();
    }
}

TxRxDriver *create_adc_rx_driver(void *driver_state, size_t driver_state_size)
{
    if (driver_state == nullptr || driver_state_size < sizeof(AvrAdcRxDriver))
    {
        return nullptr;
    }

    return new (driver_state) AvrAdcRxDriver();
}

} /* namespace csstv */

#endif /* defined(__AVR__) && CSSTV_ENABLE_TXRX */


#if defined(__AVR_ATmega8__) && CSSTV_ENABLE_TXRX

#include <avr/io.h>
#include <avr/interrupt.h>
#include <new>

#ifndef F_CPU
#define F_CPU 16000000UL
#endif

namespace csstv {

/*
 * ATmega8 ADC RX Driver
 *
 * ATmega8 has no ADCSRB/ADATE auto-trigger, so Timer1 CTC (COMPB) is used as a
 * periodic software trigger that starts an ADC conversion; ADC_vect stores the
 * result into a lock-free ring buffer.
 *
 * Sizing: kAvr8RxRingSize = 64 keeps the driver under 256 bytes.
 */
static constexpr size_t kAvr8RxRingSize = 64;
static constexpr size_t kAvr8RxRingMask = kAvr8RxRingSize - 1;
static constexpr uint8_t kAvr8AdcDefaultChannel = 0;
static constexpr uint8_t kAvr8AdcMuxMask = 0x07; /* ADC0..ADC6 (PDIP has 6, TQFP 8) */

class Avr8AdcRxDriver;

static Avr8AdcRxDriver *g_active_avr8_rx_driver = nullptr;

class Avr8AdcRxDriver : public TxRxDriver
{
public:
    Avr8AdcRxDriver()
        : initialized_(false),
          running_(false),
          adc_channel_(kAvr8AdcDefaultChannel),
          head_(0),
          tail_(0),
          overruns_(0)
    {
    }

    ~Avr8AdcRxDriver() override
    {
        deinit();
    }

    csstv_status_t init(
        TxRxDirection direction,
        uint32_t sample_rate,
        uint32_t buffer_size) override
    {
        (void)buffer_size;

        if (direction != TxRxDirection::kRx)
        {
            return CSSTV_ERROR_UNSUPPORTED_MODE;
        }

        if (sample_rate < 1000 || sample_rate > 16000)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        if (g_active_avr8_rx_driver != nullptr && g_active_avr8_rx_driver != this)
        {
            return CSSTV_ERROR_BUSY;
        }

        /* Timer1 CTC period: F_CPU / (8 * sample_rate) ticks */
        uint32_t ticks = F_CPU / (8UL * sample_rate);
        if (ticks < 2UL || ticks > 65535UL)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }
        ocr1a_value_ = static_cast<uint16_t>(ticks - 1UL);
        ocr1b_value_ = static_cast<uint16_t>((ticks / 2UL) > 0UL ? (ticks / 2UL) : 1UL);

        head_ = 0;
        tail_ = 0;
        overruns_ = 0;

        configure_adc();
        configure_timer1();

        g_active_avr8_rx_driver = this;
        initialized_ = true;

        return CSSTV_OK;
    }

    csstv_status_t start() override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_INITIALIZED;
        }
        if (running_)
        {
            return CSSTV_OK;
        }

        uint8_t sreg = SREG;
        cli();

        head_ = 0;
        tail_ = 0;
        overruns_ = 0;

        ADCSRA |= _BV(ADIE);
        ADCSRA |= _BV(ADSC); /* prime first conversion */

        TCNT1 = 0;
        TIFR |= _BV(OCF1B);
        TIMSK |= _BV(OCIE1B);
        TCCR1B = (1 << WGM12) | (1 << CS11); /* CTC, /8 */

        running_ = true;
        SREG = sreg;

        return CSSTV_OK;
    }

    csstv_status_t stop() override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_INITIALIZED;
        }

        uint8_t sreg = SREG;
        cli();

        TIMSK &= ~_BV(OCIE1B);
        TCCR1B = 0;
        ADCSRA &= ~(_BV(ADIE) | _BV(ADSC));

        running_ = false;
        SREG = sreg;

        return CSSTV_OK;
    }

    csstv_status_t write(
        const csstv_sample_t *samples,
        size_t count,
        size_t *written) override
    {
        (void)samples;
        (void)count;
        if (written != nullptr)
        {
            *written = 0;
        }
        return CSSTV_ERROR_UNSUPPORTED_MODE;
    }

    csstv_status_t read(
        csstv_sample_t *samples,
        size_t capacity,
        size_t *consumed) override
    {
        if (!initialized_ || !running_)
        {
            return CSSTV_ERROR_NOT_READY;
        }
        if (samples == nullptr || consumed == nullptr)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        size_t count = 0;
        uint8_t tail = tail_;

        while (count < capacity && tail != head_)
        {
            samples[count++] = ring_buffer_[tail];
            tail = (tail + 1) & kAvr8RxRingMask;
        }

        tail_ = tail;
        *consumed = count;

        return CSSTV_OK;
    }

    bool is_running() const override
    {
        return running_;
    }

    size_t available() const override
    {
        uint8_t head = head_;
        uint8_t tail = tail_;
        return (head - tail) & kAvr8RxRingMask;
    }

    void deinit() override
    {
        if (running_)
        {
            stop();
        }

        if (initialized_)
        {
            ADCSRA = 0;
            TCCR1A = 0;
            TCCR1B = 0;
            TIMSK &= ~(_BV(OCIE1B) | _BV(OCIE1A));

            if (g_active_avr8_rx_driver == this)
            {
                g_active_avr8_rx_driver = nullptr;
            }
            initialized_ = false;
        }
    }

    /* TIMER1_COMPB_vect: periodic software ADC trigger */
    inline void on_sample_trigger_isr()
    {
        TIFR |= _BV(OCF1B);
        if ((ADCSRA & _BV(ADSC)) == 0)
        {
            ADCSRA |= _BV(ADSC);
        }
    }

    /* ADC_vect: conversion complete */
    inline void on_adc_complete_isr()
    {
        uint8_t low = ADCL;
        uint16_t raw = (static_cast<uint16_t>(ADCH) << 8) | low;
        csstv_sample_t sample = static_cast<csstv_sample_t>((static_cast<int16_t>(raw) - 512) << 6);

        uint8_t next_head = (head_ + 1) & kAvr8RxRingMask;
        if (next_head != tail_)
        {
            ring_buffer_[head_] = sample;
            head_ = next_head;
        }
        else
        {
            overruns_++;
        }
    }

private:
    void configure_adc()
    {
#ifdef DIDR0
        if (adc_channel_ < 8)
        {
            DIDR0 |= _BV(adc_channel_);
        }
#endif

        ADMUX = _BV(REFS0) | (adc_channel_ & kAvr8AdcMuxMask);
        /* ADEN + /64 prescaler (250 kHz ADC clock @ 16 MHz) */
        ADCSRA = _BV(ADEN) | _BV(ADPS2) | _BV(ADPS1);
    }

    void configure_timer1()
    {
        TCCR1A = 0;
        TCCR1B = 0;
        TIMSK &= ~(_BV(OCIE1A) | _BV(OCIE1B));
        OCR1A = ocr1a_value_;
        OCR1B = ocr1b_value_;
    }

    bool initialized_;
    bool running_;
    uint16_t ocr1a_value_;
    uint16_t ocr1b_value_;
    uint8_t adc_channel_;

    volatile uint8_t head_;
    volatile uint8_t tail_;
    volatile uint16_t overruns_;
    csstv_sample_t ring_buffer_[kAvr8RxRingSize];
};

ISR(TIMER1_COMPB_vect)
{
    if (g_active_avr8_rx_driver != nullptr)
    {
        g_active_avr8_rx_driver->on_sample_trigger_isr();
    }
}

ISR(ADC_vect)
{
    if (g_active_avr8_rx_driver != nullptr)
    {
        g_active_avr8_rx_driver->on_adc_complete_isr();
    }
}

TxRxDriver *create_adc_rx_driver(void *driver_state, size_t driver_state_size)
{
    if (driver_state == nullptr || driver_state_size < sizeof(Avr8AdcRxDriver))
    {
        return nullptr;
    }
    return new (driver_state) Avr8AdcRxDriver();
}

} /* namespace csstv */

#endif /* defined(__AVR_ATmega8__) && CSSTV_ENABLE_TXRX */


#if (defined(__AVR_ATtiny13__) || defined(__AVR_ATtiny13A__) || \
     defined(__AVR_ATtiny25__) || defined(__AVR_ATtiny45__) || \
     defined(__AVR_ATtiny85__) || defined(__AVR_ATtiny84__) || \
     defined(__AVR_ATtiny44__) || defined(__AVR_ATtiny24__)) && \
    CSSTV_ENABLE_TXRX

#include <avr/io.h>
#include <avr/interrupt.h>
#include <new>

#ifndef F_CPU
#define F_CPU 16000000UL
#endif

namespace csstv {

/*
 * ATtiny classic ADC RX Driver
 *
 * Uses Timer0 CTC Compare Match A as the ADC auto-trigger source
 * (ADCSRB.ADTS = Timer0 Compare Match A). A TIMER0_COMPA_vect ISR only clears
 * OCF0A so the hardware trigger can fire again on the next compare match.
 * ADC_vect pushes converted samples into a lock-free ring buffer.
 *
 * These parts have a single 8-bit Timer0, so PWM TX is not provided here.
 */
static constexpr size_t kAvrTinyRxRingSize = 64;
static constexpr size_t kAvrTinyRxRingMask = kAvrTinyRxRingSize - 1;

class AvrTinyAdcRxDriver;

static AvrTinyAdcRxDriver *g_active_avr_tiny_rx_driver = nullptr;

class AvrTinyAdcRxDriver : public TxRxDriver
{
public:
    AvrTinyAdcRxDriver()
        : initialized_(false),
          running_(false),
          head_(0),
          tail_(0),
          overruns_(0)
    {
    }

    ~AvrTinyAdcRxDriver() override
    {
        deinit();
    }

    csstv_status_t init(
        TxRxDirection direction,
        uint32_t sample_rate,
        uint32_t buffer_size) override
    {
        (void)buffer_size;

        if (direction != TxRxDirection::kRx)
        {
            return CSSTV_ERROR_UNSUPPORTED_MODE;
        }

        if (sample_rate < 1000 || sample_rate > 16000)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        if (g_active_avr_tiny_rx_driver != nullptr &&
            g_active_avr_tiny_rx_driver != this)
        {
            return CSSTV_ERROR_BUSY;
        }

        /* Timer0 runs at F_CPU/64; CTC period must fit in 8 bits */
        uint32_t ticks = F_CPU / (64UL * sample_rate);
        if (ticks < 2UL || ticks > 256UL)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }
        ocr0a_value_ = static_cast<uint8_t>(ticks - 1UL);

        head_ = 0;
        tail_ = 0;
        overruns_ = 0;

        configure_adc();
        configure_timer0();

        g_active_avr_tiny_rx_driver = this;
        initialized_ = true;

        return CSSTV_OK;
    }

    csstv_status_t start() override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_INITIALIZED;
        }
        if (running_)
        {
            return CSSTV_OK;
        }

        uint8_t sreg = SREG;
        cli();

        head_ = 0;
        tail_ = 0;
        overruns_ = 0;

        ADCSRA |= _BV(ADIE);
        ADCSRA |= _BV(ADSC); /* prime first conversion */

        TCNT0 = 0;
        TIFR |= _BV(OCF0A);
        TIMSK |= _BV(OCIE0A);
        TCCR0B = (TCCR0B & ~(_BV(CS02) | _BV(CS01) | _BV(CS00))) |
                 (_BV(CS01) | _BV(CS00)); /* /64 */

        running_ = true;
        SREG = sreg;

        return CSSTV_OK;
    }

    csstv_status_t stop() override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_INITIALIZED;
        }

        uint8_t sreg = SREG;
        cli();

        TIMSK &= ~_BV(OCIE0A);
        TCCR0B &= ~(_BV(CS02) | _BV(CS01) | _BV(CS00));
        ADCSRA &= ~(_BV(ADIE) | _BV(ADSC));

        running_ = false;
        SREG = sreg;

        return CSSTV_OK;
    }

    csstv_status_t write(
        const csstv_sample_t *samples,
        size_t count,
        size_t *written) override
    {
        (void)samples;
        (void)count;
        if (written != nullptr)
        {
            *written = 0;
        }
        return CSSTV_ERROR_UNSUPPORTED_MODE;
    }

    csstv_status_t read(
        csstv_sample_t *samples,
        size_t capacity,
        size_t *consumed) override
    {
        if (!initialized_ || !running_)
        {
            return CSSTV_ERROR_NOT_READY;
        }
        if (samples == nullptr || consumed == nullptr)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        size_t count = 0;
        uint8_t tail = tail_;

        while (count < capacity && tail != head_)
        {
            samples[count++] = ring_buffer_[tail];
            tail = (tail + 1) & kAvrTinyRxRingMask;
        }

        tail_ = tail;
        *consumed = count;

        return CSSTV_OK;
    }

    bool is_running() const override
    {
        return running_;
    }

    size_t available() const override
    {
        uint8_t head = head_;
        uint8_t tail = tail_;
        return (head - tail) & kAvrTinyRxRingMask;
    }

    void deinit() override
    {
        if (running_)
        {
            stop();
        }

        if (initialized_)
        {
            ADCSRA = 0;
            ADCSRB = 0;
            TCCR0A = 0;
            TCCR0B = 0;
            TIMSK &= ~_BV(OCIE0A);

            if (g_active_avr_tiny_rx_driver == this)
            {
                g_active_avr_tiny_rx_driver = nullptr;
            }
            initialized_ = false;
        }
    }

    /* TIMER0_COMPA_vect: re-arm the ADC auto-trigger */
    inline void on_timer_tick_isr()
    {
        TIFR |= _BV(OCF0A);
    }

    /* ADC_vect: conversion complete */
    inline void on_adc_complete_isr()
    {
        uint8_t low = ADCL;
        uint16_t raw = (static_cast<uint16_t>(ADCH) << 8) | low;
        csstv_sample_t sample = static_cast<csstv_sample_t>((static_cast<int16_t>(raw) - 512) << 6);

        uint8_t next_head = (head_ + 1) & kAvrTinyRxRingMask;
        if (next_head != tail_)
        {
            ring_buffer_[head_] = sample;
            head_ = next_head;
        }
        else
        {
            overruns_++;
        }
    }

private:
    static uint8_t adc_prescaler_bits()
    {
        /* Pick the smallest prescaler keeping ADC clock in 50-200 kHz range */
        static const uint8_t prescalers[] = {1, 2, 4, 8, 16, 32, 64, 128};
        static const uint8_t bits[] = {
            0,
            _BV(ADPS0),
            _BV(ADPS1),
            _BV(ADPS1) | _BV(ADPS0),
            _BV(ADPS2),
            _BV(ADPS2) | _BV(ADPS0),
            _BV(ADPS2) | _BV(ADPS1),
            _BV(ADPS2) | _BV(ADPS1) | _BV(ADPS0)
        };

        for (size_t i = 0; i < sizeof(prescalers); ++i)
        {
            uint32_t adc_clk = F_CPU / prescalers[i];
            if (adc_clk >= 50000UL && adc_clk <= 200000UL)
            {
                return bits[i];
            }
        }

        /* Fallback: /128 */
        return _BV(ADPS2) | _BV(ADPS1) | _BV(ADPS0);
    }

    void configure_adc()
    {
#ifdef DIDR0
        DIDR0 |= _BV(0); /* ADC0 on PB5 for the 8-pin tiny family */
#endif

        ADMUX = _BV(REFS0); /* AVcc reference, ADC0 */

        /* ADEN + auto-trigger enable + ADC interrupt + prescaler */
        ADCSRA = _BV(ADEN) | _BV(ADATE) | adc_prescaler_bits();

        /* Auto-trigger source: Timer0 Compare Match A (ADTS = 0b011) */
        ADCSRB = _BV(ADTS1) | _BV(ADTS0);
    }

    void configure_timer0()
    {
        TCCR0A = _BV(WGM01); /* CTC mode */
        TCCR0B = 0;
        TIMSK &= ~_BV(OCIE0A);
        OCR0A = ocr0a_value_;
    }

    bool initialized_;
    bool running_;
    uint8_t ocr0a_value_;

    volatile uint8_t head_;
    volatile uint8_t tail_;
    volatile uint16_t overruns_;
    csstv_sample_t ring_buffer_[kAvrTinyRxRingSize];
};

ISR(TIMER0_COMPA_vect)
{
    if (g_active_avr_tiny_rx_driver != nullptr)
    {
        g_active_avr_tiny_rx_driver->on_timer_tick_isr();
    }
}

ISR(ADC_vect)
{
    if (g_active_avr_tiny_rx_driver != nullptr)
    {
        g_active_avr_tiny_rx_driver->on_adc_complete_isr();
    }
}

TxRxDriver *create_adc_rx_driver(void *driver_state, size_t driver_state_size)
{
    if (driver_state == nullptr || driver_state_size < sizeof(AvrTinyAdcRxDriver))
    {
        return nullptr;
    }
    return new (driver_state) AvrTinyAdcRxDriver();
}

} /* namespace csstv */

#endif /* ATtiny classic && CSSTV_ENABLE_TXRX */


#if defined(__AVR__) && CSSTV_ENABLE_TXRX && \
    !defined(__AVR_ATmega328P__) && !defined(__AVR_ATmega328__) && \
    !defined(__AVR_ATmega2560__) && !defined(__AVR_ATmega32U4__) && \
    !defined(__AVR_ATmega8__) && !defined(__AVR_ATmega8A__) && \
    !defined(__AVR_ATtiny13__) && !defined(__AVR_ATtiny13A__) && \
    !defined(__AVR_ATtiny25__) && !defined(__AVR_ATtiny45__) && \
    !defined(__AVR_ATtiny85__) && !defined(__AVR_ATtiny84__) && \
    !defined(__AVR_ATtiny44__) && !defined(__AVR_ATtiny24__)

namespace csstv {

TxRxDriver *create_adc_rx_driver(void *driver_state, size_t driver_state_size)
{
    (void)driver_state;
    (void)driver_state_size;
    return nullptr;
}

} /* namespace csstv */

#endif /* AVR ADC stub */
