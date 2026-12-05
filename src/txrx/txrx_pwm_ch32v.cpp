#include "csstv_txrx_driver.h"


#if (defined(CH32V003) || defined(CH32V00x) || defined(__CH32V003__)) && \
    CSSTV_ENABLE_TXRX

#include <ch32v00x.h>
#include <new>

namespace csstv {

/*
 * CH32V003 PWM TX Driver (WCH EVT ch32v00x SPL)
 *
 * - PWM carrier: TIM1_CH1 on PD2, ~62.5 kHz Fast PWM (16-bit timer).
 * - Sample tick: TIM2 update interrupt paced at sample_rate.
 * - TIM1 and TIM2 are both used, so TX and RX drivers must not run
 *   simultaneously on this part (they share TIM2's update IRQ).
 *
 * Sizing: 128-byte ring keeps the driver under 256 bytes.
 */
static constexpr size_t kCh32TxRingSize = 128;
static constexpr size_t kCh32TxRingMask = kCh32TxRingSize - 1;
static constexpr uint8_t kCh32PwmCenterDuty = 128;
static constexpr uint32_t kCh32CarrierHz = 62500UL;

class Ch32V003PwmTxDriver;

static Ch32V003PwmTxDriver *g_active_ch32_tx_driver = nullptr;

class Ch32V003PwmTxDriver : public TxRxDriver
{
public:
    Ch32V003PwmTxDriver()
        : initialized_(false),
          running_(false),
          carrier_period_(0),
          tim2_psc_(0),
          tim2_arr_(0),
          head_(0),
          tail_(0),
          underruns_(0)
    {
    }

    ~Ch32V003PwmTxDriver() override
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

        if (g_active_ch32_tx_driver != nullptr &&
            g_active_ch32_tx_driver != this)
        {
            return CSSTV_ERROR_BUSY;
        }

        const uint32_t base = SystemCoreClock;

        /* TIM1 carrier: ~62.5 kHz, period fits in 16 bits up to ~768 kHz base */
        if (base / kCh32CarrierHz == 0UL || base / kCh32CarrierHz > 65536UL)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }
        carrier_period_ = static_cast<uint16_t>(base / kCh32CarrierHz - 1UL);

        /* TIM2 sample tick: pick prescaler so ARR fits in 16 bits */
        static const uint16_t divs[] = {1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024};
        bool found = false;
        for (size_t i = 0; i < sizeof(divs) / sizeof(divs[0]); ++i)
        {
            uint32_t ticks = base / divs[i] / sample_rate;
            if (ticks >= 2UL && ticks <= 65536UL)
            {
                tim2_psc_ = static_cast<uint16_t>(i); /* PSC = log2(div) */
                tim2_arr_ = static_cast<uint16_t>(ticks - 1UL);
                found = true;
                break;
            }
        }
        if (!found)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        head_ = 0;
        tail_ = 0;
        underruns_ = 0;

        configure_hardware();

        g_active_ch32_tx_driver = this;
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

        TIM_SetCompare1(TIM1, kCh32PwmCenterDuty *
            (static_cast<uint32_t>(carrier_period_) + 1UL) / 256UL);

        TIM_Cmd(TIM1, ENABLE);
        TIM_Cmd(TIM2, ENABLE);
        __enable_irq();

        running_ = true;
        return CSSTV_OK;
    }

    csstv_status_t stop() override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_INITIALIZED;
        }

        TIM_ITConfig(TIM2, TIM_IT_Update, DISABLE);
        TIM_Cmd(TIM1, DISABLE);
        TIM_Cmd(TIM2, DISABLE);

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
            uint8_t next_head = (head + 1) & kCh32TxRingMask;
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
        size_t used = (head - tail) & kCh32TxRingMask;
        return (kCh32TxRingSize - 1) - used;
    }

    void deinit() override
    {
        if (running_)
        {
            stop();
        }

        if (initialized_)
        {
            TIM_CtrlPWMOutputs(TIM1, DISABLE);
            TIM_Cmd(TIM1, DISABLE);
            TIM_Cmd(TIM2, DISABLE);

            GPIO_InitTypeDef gpio;
            gpio.GPIO_Pin = GPIO_Pin_2;
            gpio.GPIO_Mode = GPIO_Mode_IN_FLOATING;
            gpio.GPIO_Speed = GPIO_Speed_2MHz;
            GPIO_Init(GPIOD, &gpio);

            if (g_active_ch32_tx_driver == this)
            {
                g_active_ch32_tx_driver = nullptr;
            }
            initialized_ = false;
        }
    }

    /* TIM2 update ISR: push next PWM duty */
    inline void on_sample_tick_isr()
    {
        TIM_ClearFlag(TIM2, TIM_FLAG_Update);

        uint8_t tail = tail_;
        uint32_t compare;
        if (tail != head_)
        {
            uint8_t duty = ring_buffer_[tail];
            tail_ = (tail + 1) & kCh32TxRingMask;
            compare = (static_cast<uint32_t>(duty) *
                (static_cast<uint32_t>(carrier_period_) + 1UL)) / 256UL;
        }
        else
        {
            compare = (static_cast<uint32_t>(kCh32PwmCenterDuty) *
                (static_cast<uint32_t>(carrier_period_) + 1UL)) / 256UL;
            underruns_++;
        }
        TIM_SetCompare1(TIM1, static_cast<uint16_t>(compare));
    }

private:
    void configure_hardware()
    {
        RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOD | RCC_APB2Periph_TIM1, ENABLE);
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM2, ENABLE);

        /* PD2 = TIM1_CH1 (PWM output) */
        GPIO_InitTypeDef gpio;
        gpio.GPIO_Pin = GPIO_Pin_2;
        gpio.GPIO_Mode = GPIO_Mode_AF_PP;
        gpio.GPIO_Speed = GPIO_Speed_50MHz;
        GPIO_Init(GPIOD, &gpio);

        /* TIM1: Fast PWM carrier, CH1 */
        TIM_TimeBaseInitTypeDef base;
        base.TIM_Prescaler = 0;
        base.TIM_CounterMode = TIM_CounterMode_Up;
        base.TIM_Period = carrier_period_;
        base.TIM_ClockDivision = TIM_CKD_DIV1;
        base.TIM_RepetitionCounter = 0;
        TIM_TimeBaseInit(TIM1, &base);

        TIM_OCInitTypeDef oc;
        oc.TIM_OCMode = TIM_OCMode_PWM1;
        oc.TIM_OutputState = TIM_OutputState_Enable;
        oc.TIM_Pulse = kCh32PwmCenterDuty *
            (static_cast<uint32_t>(carrier_period_) + 1UL) / 256UL;
        oc.TIM_OCPolarity = TIM_OCPolarity_High;
        TIM_OC1Init(TIM1, &oc);
        TIM_OC1PreloadConfig(TIM1, TIM_OCPreload_Disable);
        TIM_ARRPreloadConfig(TIM1, ENABLE);
        TIM_CtrlPWMOutputs(TIM1, ENABLE);

        /* TIM2: sample-rate timebase with update interrupt */
        TIM_TimeBaseInitTypeDef base2;
        base2.TIM_Prescaler = tim2_psc_;
        base2.TIM_CounterMode = TIM_CounterMode_Up;
        base2.TIM_Period = tim2_arr_;
        base2.TIM_ClockDivision = TIM_CKD_DIV1;
        base2.TIM_RepetitionCounter = 0;
        TIM_TimeBaseInit(TIM2, &base2);
        TIM_ITConfig(TIM2, TIM_IT_Update, DISABLE);
        TIM_Cmd(TIM2, DISABLE);
    }

    bool initialized_;
    bool running_;
    uint16_t carrier_period_;
    uint16_t tim2_psc_;
    uint16_t tim2_arr_;

    volatile uint8_t head_;
    volatile uint8_t tail_;
    volatile uint16_t underruns_;
    uint8_t ring_buffer_[kCh32TxRingSize];
};

extern "C" void csstv_ch32_tim2_rx_tick(void);

extern "C" void csstv_ch32_tim2_tx_tick(void)
{
    if (g_active_ch32_tx_driver != nullptr)
    {
        g_active_ch32_tx_driver->on_sample_tick_isr();
    }
}

extern "C" void TIM2_IRQHandler(void)
{
    csstv_ch32_tim2_tx_tick();
    csstv_ch32_tim2_rx_tick();
}

TxRxDriver *create_pwm_tx_driver(void *driver_state, size_t driver_state_size)
{
    if (driver_state == nullptr || driver_state_size < sizeof(Ch32V003PwmTxDriver))
    {
        return nullptr;
    }
    return new (driver_state) Ch32V003PwmTxDriver();
}

} /* namespace csstv */

#endif /* CH32V003 && CSSTV_ENABLE_TXRX */


#if (defined(CH32V203) || defined(CH32V20x) || defined(CH32V208) || \
     defined(__CH32V20x__)) && CSSTV_ENABLE_TXRX

#include <ch32v20x.h>
#include <new>

namespace csstv {

/*
 * CH32V203 / CH32V208 PWM TX Driver (WCH EVT ch32v20x SPL)
 *
 * - PWM carrier: TIM1_CH1 on PA8, ~62.5 kHz Fast PWM (16-bit timer, APB2).
 * - Sample tick: TIM2 update interrupt paced at sample_rate (APB1).
 * - TIM1 and TIM2 are both used, so TX and RX drivers must not run
 *   simultaneously on this part (they share TIM2's update IRQ).
 *
 * Requires the EVT ch32v20x peripheral library and a build define such as
 * -DCH32V203 or -DCH32V20x.
 */
static constexpr size_t kCh32V20xTxRingSize = 128;
static constexpr size_t kCh32V20xTxRingMask = kCh32V20xTxRingSize - 1;
static constexpr uint8_t kCh32V20xPwmCenterDuty = 128;
static constexpr uint32_t kCh32V20xCarrierHz = 62500UL;

class Ch32V20xPwmTxDriver;

static Ch32V20xPwmTxDriver *g_active_ch32v20x_tx_driver = nullptr;

class Ch32V20xPwmTxDriver : public TxRxDriver
{
public:
    Ch32V20xPwmTxDriver()
        : initialized_(false),
          running_(false),
          carrier_period_(0),
          tim2_psc_(0),
          tim2_arr_(0),
          head_(0),
          tail_(0),
          overruns_(0)
    {
    }

    ~Ch32V20xPwmTxDriver() override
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

        if (g_active_ch32v20x_tx_driver != nullptr &&
            g_active_ch32v20x_tx_driver != this)
        {
            return CSSTV_ERROR_BUSY;
        }

        const uint32_t base = SystemCoreClock;

        /* TIM1 carrier: ~62.5 kHz, period fits in 16 bits up to ~768 kHz base */
        if (base / kCh32V20xCarrierHz == 0UL || base / kCh32V20xCarrierHz > 65536UL)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }
        carrier_period_ = static_cast<uint16_t>(base / kCh32V20xCarrierHz - 1UL);

        /* TIM2 sample tick: pick prescaler so ARR fits in 16 bits */
        static const uint16_t divs[] = {1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024};
        bool found = false;
        for (size_t i = 0; i < sizeof(divs) / sizeof(divs[0]); ++i)
        {
            uint32_t ticks = base / divs[i] / sample_rate;
            if (ticks >= 2UL && ticks <= 65536UL)
            {
                tim2_psc_ = static_cast<uint16_t>(i); /* PSC = log2(div) */
                tim2_arr_ = static_cast<uint16_t>(ticks - 1UL);
                found = true;
                break;
            }
        }
        if (!found)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        head_ = 0;
        tail_ = 0;
        overruns_ = 0;

        configure_hardware();

        g_active_ch32v20x_tx_driver = this;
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

        TIM_SetCompare1(TIM1, kCh32V20xPwmCenterDuty *
            (static_cast<uint32_t>(carrier_period_) + 1UL) / 256UL);

        TIM_Cmd(TIM1, ENABLE);
        TIM_Cmd(TIM2, ENABLE);
        __enable_irq();

        running_ = true;
        return CSSTV_OK;
    }

    csstv_status_t stop() override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_INITIALIZED;
        }

        TIM_ITConfig(TIM2, TIM_IT_Update, DISABLE);
        TIM_Cmd(TIM1, DISABLE);
        TIM_Cmd(TIM2, DISABLE);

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
            uint8_t next_head = (head + 1) & kCh32V20xTxRingMask;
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
        size_t used = (head - tail) & kCh32V20xTxRingMask;
        return (kCh32V20xTxRingSize - 1) - used;
    }

    void deinit() override
    {
        if (running_)
        {
            stop();
        }

        if (initialized_)
        {
            TIM_CtrlPWMOutputs(TIM1, DISABLE);
            TIM_Cmd(TIM1, DISABLE);
            TIM_Cmd(TIM2, DISABLE);

            GPIO_InitTypeDef gpio;
            gpio.GPIO_Pin = GPIO_Pin_8;
            gpio.GPIO_Mode = GPIO_Mode_IN_FLOATING;
            gpio.GPIO_Speed = GPIO_Speed_2MHz;
            GPIO_Init(GPIOA, &gpio);

            if (g_active_ch32v20x_tx_driver == this)
            {
                g_active_ch32v20x_tx_driver = nullptr;
            }
            initialized_ = false;
        }
    }

    /* TIM2 update ISR: push next PWM duty */
    inline void on_sample_tick_isr()
    {
        TIM_ClearFlag(TIM2, TIM_FLAG_Update);

        uint8_t tail = tail_;
        uint32_t compare;
        if (tail != head_)
        {
            uint8_t duty = ring_buffer_[tail];
            tail_ = (tail + 1) & kCh32V20xTxRingMask;
            compare = (static_cast<uint32_t>(duty) *
                (static_cast<uint32_t>(carrier_period_) + 1UL)) / 256UL;
        }
        else
        {
            compare = (static_cast<uint32_t>(kCh32V20xPwmCenterDuty) *
                (static_cast<uint32_t>(carrier_period_) + 1UL)) / 256UL;
            overruns_++;
        }
        TIM_SetCompare1(TIM1, static_cast<uint16_t>(compare));
    }

private:
    void configure_hardware()
    {
        RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_TIM1, ENABLE);
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM2, ENABLE);

        /* PA8 = TIM1_CH1 (PWM output) */
        GPIO_InitTypeDef gpio;
        gpio.GPIO_Pin = GPIO_Pin_8;
        gpio.GPIO_Mode = GPIO_Mode_AF_PP;
        gpio.GPIO_Speed = GPIO_Speed_50MHz;
        GPIO_Init(GPIOA, &gpio);

        /* TIM1: Fast PWM carrier, CH1 */
        TIM_TimeBaseInitTypeDef base;
        base.TIM_Prescaler = 0;
        base.TIM_CounterMode = TIM_CounterMode_Up;
        base.TIM_Period = carrier_period_;
        base.TIM_ClockDivision = TIM_CKD_DIV1;
        base.TIM_RepetitionCounter = 0;
        TIM_TimeBaseInit(TIM1, &base);

        TIM_OCInitTypeDef oc;
        oc.TIM_OCMode = TIM_OCMode_PWM1;
        oc.TIM_OutputState = TIM_OutputState_Enable;
        oc.TIM_Pulse = kCh32V20xPwmCenterDuty *
            (static_cast<uint32_t>(carrier_period_) + 1UL) / 256UL;
        oc.TIM_OCPolarity = TIM_OCPolarity_High;
        TIM_OC1Init(TIM1, &oc);
        TIM_OC1PreloadConfig(TIM1, TIM_OCPreload_Disable);
        TIM_ARRPreloadConfig(TIM1, ENABLE);
        TIM_CtrlPWMOutputs(TIM1, ENABLE);

        /* TIM2: sample-rate timebase with update interrupt */
        TIM_TimeBaseInitTypeDef base2;
        base2.TIM_Prescaler = tim2_psc_;
        base2.TIM_CounterMode = TIM_CounterMode_Up;
        base2.TIM_Period = tim2_arr_;
        base2.TIM_ClockDivision = TIM_CKD_DIV1;
        base2.TIM_RepetitionCounter = 0;
        TIM_TimeBaseInit(TIM2, &base2);
        TIM_ITConfig(TIM2, TIM_IT_Update, DISABLE);
        TIM_Cmd(TIM2, DISABLE);
    }

    bool initialized_;
    bool running_;
    uint16_t carrier_period_;
    uint16_t tim2_psc_;
    uint16_t tim2_arr_;

    volatile uint8_t head_;
    volatile uint8_t tail_;
    volatile uint16_t overruns_;
    uint8_t ring_buffer_[kCh32V20xTxRingSize];
};

extern "C" void csstv_ch32v20x_tim2_rx_tick(void);

extern "C" void csstv_ch32v20x_tim2_tx_tick(void)
{
    if (g_active_ch32v20x_tx_driver != nullptr)
    {
        g_active_ch32v20x_tx_driver->on_sample_tick_isr();
    }
}

extern "C" void TIM2_IRQHandler(void)
{
    csstv_ch32v20x_tim2_tx_tick();
    csstv_ch32v20x_tim2_rx_tick();
}

TxRxDriver *create_pwm_tx_driver(void *driver_state, size_t driver_state_size)
{
    if (driver_state == nullptr || driver_state_size < sizeof(Ch32V20xPwmTxDriver))
    {
        return nullptr;
    }
    return new (driver_state) Ch32V20xPwmTxDriver();
}

} /* namespace csstv */

#endif /* CH32V20x && CSSTV_ENABLE_TXRX */


#if (defined(CH32V307) || defined(CH32V30x) || defined(CH32V305) || \
     defined(__CH32V30x__)) && CSSTV_ENABLE_TXRX

#include <ch32v30x.h>
#include <new>

namespace csstv {

/*
 * CH32V307 / CH32V305 PWM TX Driver (WCH EVT ch32v30x SPL)
 *
 * - PWM carrier: TIM1_CH1 on PA8, ~62.5 kHz Fast PWM (16-bit timer, APB2).
 * - Sample tick: TIM2 update interrupt paced at sample_rate (APB1).
 * - TIM1 and TIM2 are both used, so TX and RX drivers must not run
 *   simultaneously on this part (they share TIM2's update IRQ).
 *
 * Requires the EVT ch32v30x peripheral library and a build define such as
 * -DCH32V307 or -DCH32V30x.
 */
static constexpr size_t kCh32V30xTxRingSize = 128;
static constexpr size_t kCh32V30xTxRingMask = kCh32V30xTxRingSize - 1;
static constexpr uint8_t kCh32V30xPwmCenterDuty = 128;
static constexpr uint32_t kCh32V30xCarrierHz = 62500UL;

class Ch32V30xPwmTxDriver;

static Ch32V30xPwmTxDriver *g_active_ch32v30x_tx_driver = nullptr;

class Ch32V30xPwmTxDriver : public TxRxDriver
{
public:
    Ch32V30xPwmTxDriver()
        : initialized_(false),
          running_(false),
          carrier_period_(0),
          tim2_psc_(0),
          tim2_arr_(0),
          head_(0),
          tail_(0),
          overruns_(0)
    {
    }

    ~Ch32V30xPwmTxDriver() override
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

        if (g_active_ch32v30x_tx_driver != nullptr &&
            g_active_ch32v30x_tx_driver != this)
        {
            return CSSTV_ERROR_BUSY;
        }

        const uint32_t base = SystemCoreClock;

        /* TIM1 carrier: ~62.5 kHz, period fits in 16 bits up to ~768 kHz base */
        if (base / kCh32V30xCarrierHz == 0UL || base / kCh32V30xCarrierHz > 65536UL)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }
        carrier_period_ = static_cast<uint16_t>(base / kCh32V30xCarrierHz - 1UL);

        /* TIM2 sample tick: pick prescaler so ARR fits in 16 bits */
        static const uint16_t divs[] = {1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024};
        bool found = false;
        for (size_t i = 0; i < sizeof(divs) / sizeof(divs[0]); ++i)
        {
            uint32_t ticks = base / divs[i] / sample_rate;
            if (ticks >= 2UL && ticks <= 65536UL)
            {
                tim2_psc_ = static_cast<uint16_t>(i); /* PSC = log2(div) */
                tim2_arr_ = static_cast<uint16_t>(ticks - 1UL);
                found = true;
                break;
            }
        }
        if (!found)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        head_ = 0;
        tail_ = 0;
        overruns_ = 0;

        configure_hardware();

        g_active_ch32v30x_tx_driver = this;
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

        TIM_SetCompare1(TIM1, kCh32V30xPwmCenterDuty *
            (static_cast<uint32_t>(carrier_period_) + 1UL) / 256UL);

        TIM_Cmd(TIM1, ENABLE);
        TIM_Cmd(TIM2, ENABLE);
        __enable_irq();

        running_ = true;
        return CSSTV_OK;
    }

    csstv_status_t stop() override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_INITIALIZED;
        }

        TIM_ITConfig(TIM2, TIM_IT_Update, DISABLE);
        TIM_Cmd(TIM1, DISABLE);
        TIM_Cmd(TIM2, DISABLE);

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
            uint8_t next_head = (head + 1) & kCh32V30xTxRingMask;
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
        size_t used = (head - tail) & kCh32V30xTxRingMask;
        return (kCh32V30xTxRingSize - 1) - used;
    }

    void deinit() override
    {
        if (running_)
        {
            stop();
        }

        if (initialized_)
        {
            TIM_CtrlPWMOutputs(TIM1, DISABLE);
            TIM_Cmd(TIM1, DISABLE);
            TIM_Cmd(TIM2, DISABLE);

            GPIO_InitTypeDef gpio;
            gpio.GPIO_Pin = GPIO_Pin_8;
            gpio.GPIO_Mode = GPIO_Mode_IN_FLOATING;
            gpio.GPIO_Speed = GPIO_Speed_2MHz;
            GPIO_Init(GPIOA, &gpio);

            if (g_active_ch32v30x_tx_driver == this)
            {
                g_active_ch32v30x_tx_driver = nullptr;
            }
            initialized_ = false;
        }
    }

    /* TIM2 update ISR: push next PWM duty */
    inline void on_sample_tick_isr()
    {
        TIM_ClearFlag(TIM2, TIM_FLAG_Update);

        uint8_t tail = tail_;
        uint32_t compare;
        if (tail != head_)
        {
            uint8_t duty = ring_buffer_[tail];
            tail_ = (tail + 1) & kCh32V30xTxRingMask;
            compare = (static_cast<uint32_t>(duty) *
                (static_cast<uint32_t>(carrier_period_) + 1UL)) / 256UL;
        }
        else
        {
            compare = (static_cast<uint32_t>(kCh32V30xPwmCenterDuty) *
                (static_cast<uint32_t>(carrier_period_) + 1UL)) / 256UL;
            overruns_++;
        }
        TIM_SetCompare1(TIM1, static_cast<uint16_t>(compare));
    }

private:
    void configure_hardware()
    {
        RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_TIM1, ENABLE);
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM2, ENABLE);

        /* PA8 = TIM1_CH1 (PWM output) */
        GPIO_InitTypeDef gpio;
        gpio.GPIO_Pin = GPIO_Pin_8;
        gpio.GPIO_Mode = GPIO_Mode_AF_PP;
        gpio.GPIO_Speed = GPIO_Speed_50MHz;
        GPIO_Init(GPIOA, &gpio);

        /* TIM1: Fast PWM carrier, CH1 */
        TIM_TimeBaseInitTypeDef base;
        base.TIM_Prescaler = 0;
        base.TIM_CounterMode = TIM_CounterMode_Up;
        base.TIM_Period = carrier_period_;
        base.TIM_ClockDivision = TIM_CKD_DIV1;
        base.TIM_RepetitionCounter = 0;
        TIM_TimeBaseInit(TIM1, &base);

        TIM_OCInitTypeDef oc;
        oc.TIM_OCMode = TIM_OCMode_PWM1;
        oc.TIM_OutputState = TIM_OutputState_Enable;
        oc.TIM_Pulse = kCh32V30xPwmCenterDuty *
            (static_cast<uint32_t>(carrier_period_) + 1UL) / 256UL;
        oc.TIM_OCPolarity = TIM_OCPolarity_High;
        TIM_OC1Init(TIM1, &oc);
        TIM_OC1PreloadConfig(TIM1, TIM_OCPreload_Disable);
        TIM_ARRPreloadConfig(TIM1, ENABLE);
        TIM_CtrlPWMOutputs(TIM1, ENABLE);

        /* TIM2: sample-rate timebase with update interrupt */
        TIM_TimeBaseInitTypeDef base2;
        base2.TIM_Prescaler = tim2_psc_;
        base2.TIM_CounterMode = TIM_CounterMode_Up;
        base2.TIM_Period = tim2_arr_;
        base2.TIM_ClockDivision = TIM_CKD_DIV1;
        base2.TIM_RepetitionCounter = 0;
        TIM_TimeBaseInit(TIM2, &base2);
        TIM_ITConfig(TIM2, TIM_IT_Update, DISABLE);
        TIM_Cmd(TIM2, DISABLE);
    }

    bool initialized_;
    bool running_;
    uint16_t carrier_period_;
    uint16_t tim2_psc_;
    uint16_t tim2_arr_;

    volatile uint8_t head_;
    volatile uint8_t tail_;
    volatile uint16_t overruns_;
    uint8_t ring_buffer_[kCh32V30xTxRingSize];
};

extern "C" void csstv_ch32v30x_tim2_rx_tick(void);

extern "C" void csstv_ch32v30x_tim2_tx_tick(void)
{
    if (g_active_ch32v30x_tx_driver != nullptr)
    {
        g_active_ch32v30x_tx_driver->on_sample_tick_isr();
    }
}

extern "C" void TIM2_IRQHandler(void)
{
    csstv_ch32v30x_tim2_tx_tick();
    csstv_ch32v30x_tim2_rx_tick();
}

TxRxDriver *create_pwm_tx_driver(void *driver_state, size_t driver_state_size)
{
    if (driver_state == nullptr || driver_state_size < sizeof(Ch32V30xPwmTxDriver))
    {
        return nullptr;
    }
    return new (driver_state) Ch32V30xPwmTxDriver();
}

} /* namespace csstv */

#endif /* CH32V30x && CSSTV_ENABLE_TXRX */

