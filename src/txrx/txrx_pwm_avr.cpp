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
 * AVR PWM TX Driver Implementation
 *
 * 
 * Sizing note:
 * kAvrTxRingSize = 128 bytes (8-bit PWM duty cycle values) keeps
 * sizeof(AvrPwmTxDriver) around ~144 bytes, fitting safely inside
 * TxRxState::driver_state.
 */
static constexpr size_t kAvrTxRingSize = 128;
static constexpr size_t kAvrTxRingMask = kAvrTxRingSize - 1;
static constexpr uint8_t kAvrPwmCenterDuty = 128;

class AvrPwmTxDriver;

/* Global pointer required to route ISR(TIMER0_COMPA_vect) to the active instance */
static AvrPwmTxDriver *g_active_avr_tx_driver = nullptr;

class AvrPwmTxDriver : public TxRxDriver
{
public:
    AvrPwmTxDriver()
        : initialized_(false),
          running_(false),
          sample_rate_(8000),
          tick_step_(31),
          head_(0),
          tail_(0),
          underruns_(0)
    {
    }

    ~AvrPwmTxDriver() override
    {
        deinit();
    }

    csstv_status_t init(
        TxRxDirection direction,
        uint32_t sample_rate,
        uint32_t buffer_size) override
    {
        (void)buffer_size;

        if (direction != TxRxDirection::kTx)
        {
            return CSSTV_ERROR_UNSUPPORTED_MODE;
        }

        if (sample_rate < 2000 || sample_rate > 24000)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        /* Only one hardware PWM TX instance can be active at a time */
        if (g_active_avr_tx_driver != nullptr && g_active_avr_tx_driver != this)
        {
            return CSSTV_ERROR_BUSY;
        }

        sample_rate_ = sample_rate;
        head_ = 0;
        tail_ = 0;
        underruns_ = 0;

        /*
         * Calculate Timer0 Compare Match A step size.
         * Timer0 runs with a /64 prescaler (16 MHz / 64 = 250,000 ticks/sec).
         * Adding tick_step_ to OCR0A on each interrupt advances the compare
         * target modulo 256 without resetting TCNT0.
         */
        uint32_t timer0_hz = F_CPU / 64UL;
        uint32_t step = (timer0_hz + (sample_rate_ / 2)) / sample_rate_;
        if (step == 0 || step > 255)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }
        tick_step_ = static_cast<uint8_t>(step);

        configure_pwm_hardware();

        g_active_avr_tx_driver = this;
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

        underruns_ = 0;

        /* Set neutral DC bias before enabling PWM output */
        CSSTV_AVR_PWM_OCR_REG = kAvrPwmCenterDuty;

        /* Enable PWM carrier timer clock */
        CSSTV_AVR_PWM_TCCRB_REG = CSSTV_AVR_PWM_CS_BITS;

        /* Schedule first sample interrupt and clear pending compare flag */
        OCR0A = TCNT0 + tick_step_;
        TIFR0 |= _BV(OCF0A);
        TIMSK0 |= _BV(OCIE0A);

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

        /* Disable sample rate interrupt */
        TIMSK0 &= ~_BV(OCIE0A);

        /* Return PWM duty cycle to neutral mid-rail (50%) to avoid audio pop */
        CSSTV_AVR_PWM_OCR_REG = kAvrPwmCenterDuty;

        running_ = false;
        SREG = sreg;

        return CSSTV_OK;
    }

    csstv_status_t write(
        const csstv_sample_t *samples,
        size_t count,
        size_t *written) override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_READY;
        }

        if (samples == nullptr || written == nullptr)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        size_t pushed = 0;
        uint8_t head = head_;

        while (pushed < count)
        {
            uint8_t next_head = (head + 1) & kAvrTxRingMask;
            if (next_head == tail_)
            {
                /* Ring buffer full */
                break;
            }

            /*
             * Convert signed 16-bit sample (-32768..32767) to unsigned 8-bit
             * PWM duty cycle (0..255), centered at 128.
             */
            int16_t s = samples[pushed++];
            uint8_t duty = static_cast<uint8_t>((static_cast<int32_t>(s) + 32768) >> 8);

            ring_buffer_[head] = duty;
            head = next_head;
        }

        head_ = head;
        *written = pushed;

        return CSSTV_OK;
    }

    csstv_status_t read(
        csstv_sample_t *samples,
        size_t capacity,
        size_t *consumed) override
    {
        (void)samples;
        (void)capacity;
        if (consumed != nullptr)
        {
            *consumed = 0;
        }

        return CSSTV_ERROR_UNSUPPORTED_MODE; /* TX only */
    }

    bool is_running() const override
    {
        return running_;
    }

    size_t available() const override
    {
        /* Returns free space (number of samples that can be written) */
        uint8_t head = head_;
        uint8_t tail = tail_;
        size_t used = (head - tail) & kAvrTxRingMask;
        return (kAvrTxRingSize - 1) - used;
    }

    void deinit() override
    {
        if (running_)
        {
            stop();
        }

        if (initialized_)
        {
            /* Disconnect PWM output pin and stop carrier timer */
            CSSTV_AVR_PWM_TCCRA_REG = 0;
            CSSTV_AVR_PWM_TCCRB_REG = 0;
            CSSTV_AVR_PWM_DDR &= ~_BV(CSSTV_AVR_PWM_PIN);

            if (g_active_avr_tx_driver == this)
            {
                g_active_avr_tx_driver = nullptr;
            }
            initialized_ = false;
        }
    }

    /* Invoked exclusively from ISR(TIMER0_COMPA_vect) */
    inline void on_sample_tick_isr()
    {
        /* Schedule next sample interrupt (wraps naturally at 8 bits) */
        OCR0A += tick_step_;

        uint8_t tail = tail_;
        if (tail != head_)
        {
            CSSTV_AVR_PWM_OCR_REG = ring_buffer_[tail];
            tail_ = (tail + 1) & kAvrTxRingMask;
        }
        else
        {
            /* Buffer underrun: hold neutral 50% duty cycle */
            CSSTV_AVR_PWM_OCR_REG = kAvrPwmCenterDuty;
            underruns_++;
        }
    }

private:
    void configure_pwm_hardware()
    {
        /* Configure PWM pin as output */
        CSSTV_AVR_PWM_DDR |= _BV(CSSTV_AVR_PWM_PIN);

        /* Ensure Timer0 prescaler is /64 (standard Arduino/AVR setup) */
        TCCR0B = (TCCR0B & ~(_BV(CS02) | _BV(CS01) | _BV(CS00))) | (_BV(CS01) | _BV(CS00));

        /* Configure Fast PWM mode, non-inverting output */
        CSSTV_AVR_PWM_OCR_REG = kAvrPwmCenterDuty;
        CSSTV_AVR_PWM_TCCRA_REG = CSSTV_AVR_PWM_COM_BITS | CSSTV_AVR_PWM_WGM_A_BITS;
        CSSTV_AVR_PWM_TCCRB_REG = 0; /* Keep stopped until start() */
    }

    bool initialized_;
    bool running_;
    uint32_t sample_rate_;
    uint8_t tick_step_;

    volatile uint8_t head_;
    volatile uint8_t tail_;
    volatile uint16_t underruns_;
    uint8_t ring_buffer_[kAvrTxRingSize];
};

/* Sample rate timer interrupt vector */
ISR(TIMER0_COMPA_vect)
{
    if (g_active_avr_tx_driver != nullptr)
    {
        g_active_avr_tx_driver->on_sample_tick_isr();
    }
}

TxRxDriver *create_pwm_tx_driver(void *driver_state, size_t driver_state_size)
{
    if (driver_state == nullptr || driver_state_size < sizeof(AvrPwmTxDriver))
    {
        return nullptr;
    }

    return new (driver_state) AvrPwmTxDriver();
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
 * ATmega8 PWM TX Driver
 *
 * Sample tick: Timer1 in CTC mode (/8 prescaler) generates TIMER1_COMPA_vect.
 * PWM carrier: Timer2 in Fast PWM mode, non-inverting output on PB3 (OC2).
 *
 * Sizing: kAvr8TxRingSize = 128 keeps the driver well under 256 bytes.
 */
static constexpr size_t kAvr8TxRingSize = 128;
static constexpr size_t kAvr8TxRingMask = kAvr8TxRingSize - 1;
static constexpr uint8_t kAvr8PwmCenterDuty = 128;

class Avr8PwmTxDriver;

static Avr8PwmTxDriver *g_active_avr8_tx_driver = nullptr;

class Avr8PwmTxDriver : public TxRxDriver
{
public:
    Avr8PwmTxDriver()
        : initialized_(false),
          running_(false),
          head_(0),
          tail_(0),
          underruns_(0)
    {
    }

    ~Avr8PwmTxDriver() override
    {
        deinit();
    }

    csstv_status_t init(
        TxRxDirection direction,
        uint32_t sample_rate,
        uint32_t buffer_size) override
    {
        (void)buffer_size;

        if (direction != TxRxDirection::kTx)
        {
            return CSSTV_ERROR_UNSUPPORTED_MODE;
        }

        if (sample_rate < 2000 || sample_rate > 24000)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        if (g_active_avr8_tx_driver != nullptr && g_active_avr8_tx_driver != this)
        {
            return CSSTV_ERROR_BUSY;
        }

        /* Timer1 CTC period: F_CPU / (8 * sample_rate) ticks */
        uint32_t ticks = F_CPU / (8UL * sample_rate);
        if (ticks < 2UL || ticks > 65536UL)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }
        ocr1a_value_ = static_cast<uint16_t>(ticks - 1UL);

        head_ = 0;
        tail_ = 0;
        underruns_ = 0;

        configure_hardware();

        g_active_avr8_tx_driver = this;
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
        underruns_ = 0;

        OCR2 = kAvr8PwmCenterDuty;

        /* Start Timer2 PWM carrier (no prescaler -> F_CPU/256) */
        TCCR2 = (1 << WGM21) | (1 << WGM20) | (1 << COM21) | (1 << CS20);

        /* Start Timer1 CTC sample clock */
        TCNT1 = 0;
        TIFR |= _BV(OCF1A);
        TIMSK |= _BV(OCIE1A);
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

        TIMSK &= ~_BV(OCIE1A);
        TCCR1B = 0;
        TCCR2 = 0;
        OCR2 = kAvr8PwmCenterDuty;

        running_ = false;
        SREG = sreg;

        return CSSTV_OK;
    }

    csstv_status_t write(
        const csstv_sample_t *samples,
        size_t count,
        size_t *written) override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_READY;
        }
        if (samples == nullptr || written == nullptr)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        size_t pushed = 0;
        uint8_t head = head_;

        while (pushed < count)
        {
            uint8_t next_head = (head + 1) & kAvr8TxRingMask;
            if (next_head == tail_)
            {
                break;
            }

            int16_t s = samples[pushed++];
            uint8_t duty = static_cast<uint8_t>((static_cast<int32_t>(s) + 32768) >> 8);

            ring_buffer_[head] = duty;
            head = next_head;
        }

        head_ = head;
        *written = pushed;

        return CSSTV_OK;
    }

    csstv_status_t read(
        csstv_sample_t *samples,
        size_t capacity,
        size_t *consumed) override
    {
        (void)samples;
        (void)capacity;
        if (consumed != nullptr)
        {
            *consumed = 0;
        }
        return CSSTV_ERROR_UNSUPPORTED_MODE;
    }

    bool is_running() const override
    {
        return running_;
    }

    size_t available() const override
    {
        uint8_t head = head_;
        uint8_t tail = tail_;
        size_t used = (head - tail) & kAvr8TxRingMask;
        return (kAvr8TxRingSize - 1) - used;
    }

    void deinit() override
    {
        if (running_)
        {
            stop();
        }

        if (initialized_)
        {
            DDRB &= ~_BV(PB3);
            TCCR2 = 0;

            if (g_active_avr8_tx_driver == this)
            {
                g_active_avr8_tx_driver = nullptr;
            }
            initialized_ = false;
        }
    }

    inline void on_sample_tick_isr()
    {
        uint8_t tail = tail_;
        if (tail != head_)
        {
            OCR2 = ring_buffer_[tail];
            tail_ = (tail + 1) & kAvr8TxRingMask;
        }
        else
        {
            OCR2 = kAvr8PwmCenterDuty;
            underruns_++;
        }
    }

private:
    void configure_hardware()
    {
        DDRB |= _BV(PB3); /* OC2 output */
        OCR2 = kAvr8PwmCenterDuty;
        TCCR2 = 0;
        TCCR1A = 0;
        TCCR1B = 0;
        TIMSK &= ~_BV(OCIE1A);
        OCR1A = ocr1a_value_;
    }

    bool initialized_;
    bool running_;
    uint16_t ocr1a_value_;

    volatile uint8_t head_;
    volatile uint8_t tail_;
    volatile uint16_t underruns_;
    uint8_t ring_buffer_[kAvr8TxRingSize];
};

ISR(TIMER1_COMPA_vect)
{
    if (g_active_avr8_tx_driver != nullptr)
    {
        TIFR |= _BV(OCF1A);
        g_active_avr8_tx_driver->on_sample_tick_isr();
    }
}

TxRxDriver *create_pwm_tx_driver(void *driver_state, size_t driver_state_size)
{
    if (driver_state == nullptr || driver_state_size < sizeof(Avr8PwmTxDriver))
    {
        return nullptr;
    }
    return new (driver_state) Avr8PwmTxDriver();
}

} /* namespace csstv */

#endif /* defined(__AVR_ATmega8__) && CSSTV_ENABLE_TXRX */


#if (defined(__AVR_ATtiny25__) || defined(__AVR_ATtiny45__) || \
     defined(__AVR_ATtiny85__) || defined(__AVR_ATtiny84__) || \
     defined(__AVR_ATtiny44__) || defined(__AVR_ATtiny24__)) && \
    CSSTV_ENABLE_TXRX

#include <avr/io.h>
#include <avr/interrupt.h>
#include <new>

#ifndef F_CPU
#define F_CPU 8000000UL
#endif

namespace csstv {

/*
 * ATtiny classic PWM TX Driver (ATtiny25/45/85/84/44/24)
 *
 * Sample tick: Timer1 (16-bit) in CTC mode generates TIMER1_COMPA_vect at
 * exactly F_CPU / (OCR1A + 1) = sample_rate.
 *
 * PWM carrier: Timer0 in Fast PWM mode (TOP = 0xFF, no prescaler) gives a
 * F_CPU/256 carrier (~31.25 kHz at 8 MHz) with 8-bit duty resolution on
 * OC0B / PB1 (physical pin 6).
 *
 * Note: the ADC RX driver for this family also uses Timer0 (CTC mode), so
 * TX and RX cannot run simultaneously on these parts.
 */
static constexpr size_t kAvrTiny85TxRingSize = 128;
static constexpr size_t kAvrTiny85TxRingMask = kAvrTiny85TxRingSize - 1;
static constexpr uint8_t kAvrTiny85PwmCenterDuty = 128;

class AvrTiny85PwmTxDriver;

static AvrTiny85PwmTxDriver *g_active_avr_tiny85_tx_driver = nullptr;

class AvrTiny85PwmTxDriver : public TxRxDriver
{
public:
    AvrTiny85PwmTxDriver()
        : initialized_(false),
          running_(false),
          head_(0),
          tail_(0),
          underruns_(0)
    {
    }

    ~AvrTiny85PwmTxDriver() override
    {
        deinit();
    }

    csstv_status_t init(
        TxRxDirection direction,
        uint32_t sample_rate,
        uint32_t buffer_size) override
    {
        (void)buffer_size;

        if (direction != TxRxDirection::kTx)
        {
            return CSSTV_ERROR_UNSUPPORTED_MODE;
        }

        if (sample_rate < 2000 || sample_rate > 48000)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        if (g_active_avr_tiny85_tx_driver != nullptr &&
            g_active_avr_tiny85_tx_driver != this)
        {
            return CSSTV_ERROR_BUSY;
        }

        /* Timer1 runs at full F_CPU (no prescaler), CTC period = ticks */
        uint32_t ticks = F_CPU / sample_rate;
        if (ticks < 2UL || ticks > 65536UL)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }
        ocr1a_value_ = static_cast<uint16_t>(ticks - 1UL);

        head_ = 0;
        tail_ = 0;
        underruns_ = 0;

        configure_hardware();

        g_active_avr_tiny85_tx_driver = this;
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
        underruns_ = 0;

        OCR0B = kAvrTiny85PwmCenterDuty;

        /* Timer0 Fast PWM, TOP = 0xFF, non-inverting OC0B, no prescaler */
        TCCR0A = _BV(WGM01) | _BV(WGM00) | _BV(COM0B1);
        TCCR0B = _BV(CS00); /* /1 */

        /* Timer1 CTC sample clock, no prescaler */
        TCNT1 = 0;
        TIFR |= _BV(OCF1A);
        TIMSK |= _BV(OCIE1A);
        TCCR1A = 0;
        TCCR1B = _BV(WGM12); /* CTC, TOP = OCR1A */
        OCR1A = ocr1a_value_;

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

        TIMSK &= ~_BV(OCIE1A);
        TCCR1B = 0;
        TCCR0A = 0;
        TCCR0B = 0;
        OCR0B = kAvrTiny85PwmCenterDuty;

        running_ = false;
        SREG = sreg;

        return CSSTV_OK;
    }

    csstv_status_t write(
        const csstv_sample_t *samples,
        size_t count,
        size_t *written) override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_READY;
        }
        if (samples == nullptr || written == nullptr)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        size_t pushed = 0;
        uint8_t head = head_;

        while (pushed < count)
        {
            uint8_t next_head = (head + 1) & kAvrTiny85TxRingMask;
            if (next_head == tail_)
            {
                break;
            }

            int16_t s = samples[pushed++];
            uint8_t duty = static_cast<uint8_t>((static_cast<int32_t>(s) + 32768) >> 8);

            ring_buffer_[head] = duty;
            head = next_head;
        }

        head_ = head;
        *written = pushed;

        return CSSTV_OK;
    }

    csstv_status_t read(
        csstv_sample_t *samples,
        size_t capacity,
        size_t *consumed) override
    {
        (void)samples;
        (void)capacity;
        if (consumed != nullptr)
        {
            *consumed = 0;
        }
        return CSSTV_ERROR_UNSUPPORTED_MODE;
    }

    bool is_running() const override
    {
        return running_;
    }

    size_t available() const override
    {
        uint8_t head = head_;
        uint8_t tail = tail_;
        size_t used = (head - tail) & kAvrTiny85TxRingMask;
        return (kAvrTiny85TxRingSize - 1) - used;
    }

    void deinit() override
    {
        if (running_)
        {
            stop();
        }

        if (initialized_)
        {
            DDRB &= ~_BV(PB1); /* OC0B output off */
            TCCR0A = 0;
            TCCR0B = 0;
            TCCR1A = 0;
            TCCR1B = 0;
            TIMSK &= ~_BV(OCIE1A);

            if (g_active_avr_tiny85_tx_driver == this)
            {
                g_active_avr_tiny85_tx_driver = nullptr;
            }
            initialized_ = false;
        }
    }

    inline void on_sample_tick_isr()
    {
        uint8_t tail = tail_;
        if (tail != head_)
        {
            OCR0B = ring_buffer_[tail];
            tail_ = (tail + 1) & kAvrTiny85TxRingMask;
        }
        else
        {
            OCR0B = kAvrTiny85PwmCenterDuty;
            underruns_++;
        }
    }

private:
    void configure_hardware()
    {
        DDRB |= _BV(PB1); /* OC0B output */
        OCR0B = kAvrTiny85PwmCenterDuty;
        TCCR0A = 0;
        TCCR0B = 0;
        TCCR1A = 0;
        TCCR1B = 0;
        TIMSK &= ~_BV(OCIE1A);
        OCR1A = ocr1a_value_;
    }

    bool initialized_;
    bool running_;
    uint16_t ocr1a_value_;

    volatile uint8_t head_;
    volatile uint8_t tail_;
    volatile uint16_t underruns_;
    uint8_t ring_buffer_[kAvrTiny85TxRingSize];
};

ISR(TIMER1_COMPA_vect)
{
    if (g_active_avr_tiny85_tx_driver != nullptr)
    {
        TIFR |= _BV(OCF1A);
        g_active_avr_tiny85_tx_driver->on_sample_tick_isr();
    }
}

TxRxDriver *create_pwm_tx_driver(void *driver_state, size_t driver_state_size)
{
    if (driver_state == nullptr || driver_state_size < sizeof(AvrTiny85PwmTxDriver))
    {
        return nullptr;
    }
    return new (driver_state) AvrTiny85PwmTxDriver();
}

} /* namespace csstv */

#endif /* ATtiny25/45/85 && CSSTV_ENABLE_TXRX */


#if defined(__AVR__) && CSSTV_ENABLE_TXRX && \
    !defined(__AVR_ATmega328P__) && !defined(__AVR_ATmega328__) && \
    !defined(__AVR_ATmega2560__) && !defined(__AVR_ATmega32U4__) && \
    !defined(__AVR_ATmega8__) && !defined(__AVR_ATmega8A__) && \
    !defined(__AVR_ATtiny25__) && !defined(__AVR_ATtiny45__) && \
    !defined(__AVR_ATtiny85__) && !defined(__AVR_ATtiny84__) && \
    !defined(__AVR_ATtiny44__) && !defined(__AVR_ATtiny24__)

namespace csstv {

TxRxDriver *create_pwm_tx_driver(void *driver_state, size_t driver_state_size)
{
    (void)driver_state;
    (void)driver_state_size;
    return nullptr;
}

} /* namespace csstv */

#endif /* AVR PWM stub */
