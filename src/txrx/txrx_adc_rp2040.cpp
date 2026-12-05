#include "csstv_txrx_driver.h"

#if defined(__arm__) && CSSTV_ENABLE_TXRX

#include "arm_hal.h"

#if defined(CSSTV_ARM_PLATFORM_RP2XXX)

#include "hardware/timer.h"
#include <new>

namespace csstv {

/*
 * RP2040 / RP2350 ADC RX Driver (Pico SDK)
 *
 * - ADC: hardware ADC on the configured GPIO (default GP26 / ADC0),
 *   single-ended 12-bit.
 * - Sample tick: TIMER1 alarm0 re-armed every SystemCoreClock/sample_rate
 *   cycles; the ISR reads the ADC and pushes a scaled PCM sample.
 *
 * Uses TIMER1 so it can run concurrently with the PWM TX driver (TIMER0).
 *
 * Sizing: 64-sample ring keeps the driver under 256 bytes.
 */
static constexpr size_t kRpRxRingSize = 64;
static constexpr size_t kRpRxRingMask = kRpRxRingSize - 1;

class Rp2040AdcRxDriver;

static Rp2040AdcRxDriver *g_active_rp_rx_driver = nullptr;

class Rp2040AdcRxDriver : public TxRxDriver
{
public:
    Rp2040AdcRxDriver()
        : initialized_(false),
          running_(false),
          tick_cycles_(0),
          head_(0),
          tail_(0),
          overruns_(0)
    {
    }

    ~Rp2040AdcRxDriver() override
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

        const uint32_t sys_hz = clock_get_hz(clk_sys);
        if (sample_rate == 0U || sys_hz / sample_rate < 8UL)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }
        tick_cycles_ = sys_hz / sample_rate;

        const ArmHardwareConfig cfg = get_default_arm_config();
        adc_channel_ = cfg.adc_channel;

        head_ = 0;
        tail_ = 0;
        overruns_ = 0;

        configure_hardware(cfg.adc_gpio);

        g_active_rp_rx_driver = this;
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

        head_ = 0;
        tail_ = 0;
        overruns_ = 0;

        arm_timer1_alarm();
        irq_set_exclusive_handler(TIMER1_IRQ_0, timer1_irq_handler);
        irq_set_enabled(TIMER1_IRQ_0, true);

        running_ = true;
        return CSSTV_OK;
    }

    csstv_status_t stop() override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_INITIALIZED;
        }

        irq_set_enabled(TIMER1_IRQ_0, false);
        running_ = false;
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
            return CSSTV_ERROR_INVALID_ARGUMENT;
        }

        size_t count = 0;
        uint8_t tail = tail_;

        while (count < capacity && tail != head_)
        {
            samples[count++] = ring_buffer_[tail];
            tail = (tail + 1) & kRpRxRingMask;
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
        return (head - tail) & kRpRxRingMask;
    }

    void deinit() override
    {
        if (running_)
        {
            stop();
        }

        if (initialized_)
        {
            if (g_active_rp_rx_driver == this)
            {
                g_active_rp_rx_driver = nullptr;
            }
            initialized_ = false;
        }
    }

    /* TIMER1 alarm0 ISR: sample ADC and push PCM */
    inline void on_sample_tick_isr()
    {
        adc_select_input(adc_channel_);
        uint16_t raw = adc_read();
        csstv_sample_t sample = arm_adc12_to_pcm16(raw);

        uint8_t next_head = (head_ + 1) & kRpRxRingMask;
        if (next_head != tail_)
        {
            ring_buffer_[head_] = sample;
            head_ = next_head;
        }
        else
        {
            overruns_++;
        }
        arm_timer1_alarm();
    }

private:
    static uint64_t timer_now()
    {
        return (static_cast<uint64_t>(timer1_hw->timerawh) << 32) |
               timer1_hw->timerawl;
    }

    void arm_timer1_alarm()
    {
        timer1_hw->alarm[0] = timer_now() + tick_cycles_;
        timer1_hw->intr = TIMER_INTR_ALARM0_BITS;
    }

    static void timer1_irq_handler()
    {
        if (g_active_rp_rx_driver != nullptr)
        {
            g_active_rp_rx_driver->on_sample_tick_isr();
        }
        else
        {
            timer1_hw->intr = TIMER_INTR_ALARM0_BITS;
        }
    }

    void configure_hardware(uint8_t gpio)
    {
        adc_init();
        adc_gpio_init(gpio);
        adc_select_input(adc_channel_);
    }

    bool initialized_;
    bool running_;
    uint64_t tick_cycles_;
    uint8_t adc_channel_;

    volatile uint8_t head_;
    volatile uint8_t tail_;
    volatile uint16_t overruns_;
    csstv_sample_t ring_buffer_[kRpRxRingSize];
};

TxRxDriver *create_adc_rx_driver(void *driver_state, size_t driver_state_size)
{
    if (driver_state == nullptr || driver_state_size < sizeof(Rp2040AdcRxDriver))
    {
        return nullptr;
    }
    return new (driver_state) Rp2040AdcRxDriver();
}

} /* namespace csstv */

#endif /* CSSTV_ARM_PLATFORM_RP2XXX */
#endif /* defined(__arm__) && CSSTV_ENABLE_TXRX */
