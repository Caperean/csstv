#include "csstv_txrx_driver.h"

#if defined(__arm__) && CSSTV_ENABLE_TXRX

#include "arm_hal.h"

#if defined(CSSTV_ARM_PLATFORM_RP2XXX)

#include "hardware/timer.h"
#include <new>

namespace csstv {

/*
 * RP2040 / RP2350 PWM TX Driver (Pico SDK)
 *
 * - PWM carrier: hardware PWM slice on the configured GPIO (default GP15),
 *   free-running at ~122 kHz with 1024-step resolution.
 * - Sample tick: TIMER0 alarm0 re-armed every SystemCoreClock/sample_rate
 *   cycles; the ISR pops the next duty value into the PWM channel.
 *
 * Sizing: 128-byte ring keeps the driver under 256 bytes.
 */
static constexpr size_t kRpTxRingSize = 128;
static constexpr size_t kRpTxRingMask = kRpTxRingSize - 1;
static constexpr uint16_t kRpPwmCenterDuty = kDefaultArmPwmWrap / 2;

class Rp2040PwmTxDriver;

static Rp2040PwmTxDriver *g_active_rp_tx_driver = nullptr;

class Rp2040PwmTxDriver : public TxRxDriver
{
public:
    Rp2040PwmTxDriver()
        : initialized_(false),
          running_(false),
          tick_cycles_(0),
          slice_(0),
          channel_(0),
          head_(0),
          tail_(0),
          underruns_(0)
    {
    }

    ~Rp2040PwmTxDriver() override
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

        const uint32_t sys_hz = clock_get_hz(clk_sys);
        if (sample_rate == 0U || sys_hz / sample_rate < 8UL)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }
        tick_cycles_ = sys_hz / sample_rate;

        const ArmHardwareConfig cfg = get_default_arm_config();
        slice_ = pwm_gpio_to_slice_num(cfg.pwm_gpio);
        channel_ = pwm_gpio_to_channel(cfg.pwm_gpio);

        head_ = 0;
        tail_ = 0;
        underruns_ = 0;

        configure_hardware(cfg.pwm_gpio);

        g_active_rp_tx_driver = this;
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
        underruns_ = 0;

        pwm_set_chan_level(slice_, channel_, kRpPwmCenterDuty);
        pwm_set_enabled(slice_, channel_, true);

        arm_timer0_alarm();
        irq_set_exclusive_handler(TIMER0_IRQ_0, timer0_irq_handler);
        irq_set_enabled(TIMER0_IRQ_0, true);

        running_ = true;
        return CSSTV_OK;
    }

    csstv_status_t stop() override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_INITIALIZED;
        }

        irq_set_enabled(TIMER0_IRQ_0, false);
        pwm_set_enabled(slice_, channel_, false);
        pwm_set_chan_level(slice_, channel_, kRpPwmCenterDuty);

        running_ = false;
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
            return CSSTV_ERROR_INVALID_ARGUMENT;
        }

        size_t pushed = 0;
        uint8_t head = head_;

        while (pushed < count)
        {
            uint8_t next_head = (head + 1) & kRpTxRingMask;
            if (next_head == tail_)
            {
                break;
            }
            int16_t s = samples[pushed++];
            uint8_t duty8 = static_cast<uint8_t>((static_cast<int32_t>(s) + 32768) >> 8);
            /* Expand 8-bit duty to 10-bit PWM range */
            ring_buffer_[head] = static_cast<uint16_t>(duty8 * 4 + (duty8 >> 6));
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
        size_t used = (head - tail) & kRpTxRingMask;
        return (kRpTxRingSize - 1) - used;
    }

    void deinit() override
    {
        if (running_)
        {
            stop();
        }

        if (initialized_)
        {
            pwm_set_enabled(slice_, channel_, false);
            if (g_active_rp_tx_driver == this)
            {
                g_active_rp_tx_driver = nullptr;
            }
            initialized_ = false;
        }
    }

    /* TIMER0 alarm0 ISR: push next PWM duty */
    inline void on_sample_tick_isr()
    {
        uint8_t tail = tail_;
        if (tail != head_)
        {
            pwm_set_chan_level(slice_, channel_, ring_buffer_[tail]);
            tail_ = (tail + 1) & kRpTxRingMask;
        }
        else
        {
            pwm_set_chan_level(slice_, channel_, kRpPwmCenterDuty);
            underruns_++;
        }
        arm_timer0_alarm();
    }

private:
    static uint64_t timer_now()
    {
        return (static_cast<uint64_t>(timer0_hw->timerawh) << 32) |
               timer0_hw->timerawl;
    }

    void arm_timer0_alarm()
    {
        timer0_hw->alarm[0] = timer_now() + tick_cycles_;
        timer0_hw->intr = TIMER_INTR_ALARM0_BITS;
    }

    static void timer0_irq_handler()
    {
        if (g_active_rp_tx_driver != nullptr)
        {
            g_active_rp_tx_driver->on_sample_tick_isr();
        }
        else
        {
            timer0_hw->intr = TIMER_INTR_ALARM0_BITS;
        }
    }

    void configure_hardware(uint8_t gpio)
    {
        const ArmHardwareConfig cfg = get_default_arm_config();
        gpio_set_function(gpio, GPIO_FUNC_PWM);

        pwm_config cfg_pwm = pwm_get_default_config();
        pwm_config_set_wrap(&cfg_pwm, kDefaultArmPwmWrap - 1);
        pwm_config_set_clkdiv(&cfg_pwm, 1.0f);
        pwm_init(slice_, &cfg_pwm, false);

        (void)cfg;
    }

    bool initialized_;
    bool running_;
    uint64_t tick_cycles_;
    uint slice_;
    uint channel_;

    volatile uint8_t head_;
    volatile uint8_t tail_;
    volatile uint16_t underruns_;
    uint16_t ring_buffer_[kRpTxRingSize];
};

TxRxDriver *create_pwm_tx_driver(void *driver_state, size_t driver_state_size)
{
    if (driver_state == nullptr || driver_state_size < sizeof(Rp2040PwmTxDriver))
    {
        return nullptr;
    }
    return new (driver_state) Rp2040PwmTxDriver();
}

} /* namespace csstv */

#endif /* CSSTV_ARM_PLATFORM_RP2XXX */
#endif /* defined(__arm__) && CSSTV_ENABLE_TXRX */
