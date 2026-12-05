#include "csstv_txrx_driver.h"


#if (defined(CH32V003) || defined(CH32V00x) || defined(__CH32V003__)) && \
    CSSTV_ENABLE_TXRX

#include <ch32v00x.h>
#include <new>

namespace csstv {

/*
 * CH32V003 ADC RX Driver (WCH EVT ch32v00x SPL)
 *
 * - ADC1 runs in continuous single-channel mode (default channel 0 = PA2).
 * - TIM2 update interrupt paced at sample_rate reads the latest conversion.
 * - Shares TIM2's update IRQ with the PWM TX driver: run TX or RX, not both.
 *
 * Sizing: 64-sample ring keeps the driver under 256 bytes.
 */
static constexpr size_t kCh32RxRingSize = 64;
static constexpr size_t kCh32RxRingMask = kCh32RxRingSize - 1;
static constexpr uint8_t kCh32AdcChannel = ADC_Channel_0; /* PA2 */

class Ch32V003AdcRxDriver;

static Ch32V003AdcRxDriver *g_active_ch32_rx_driver = nullptr;

class Ch32V003AdcRxDriver : public TxRxDriver
{
public:
    Ch32V003AdcRxDriver()
        : initialized_(false),
          running_(false),
          tim2_psc_(0),
          tim2_arr_(0),
          head_(0),
          tail_(0),
          overruns_(0)
    {
    }

    ~Ch32V003AdcRxDriver() override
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

        if (sample_rate < 1000 || sample_rate > 48000)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        if (g_active_ch32_rx_driver != nullptr &&
            g_active_ch32_rx_driver != this)
        {
            return CSSTV_ERROR_BUSY;
        }

        const uint32_t base = SystemCoreClock;

        /* TIM2 sample tick: pick prescaler so ARR fits in 16 bits */
        static const uint16_t divs[] = {1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024};
        bool found = false;
        for (size_t i = 0; i < sizeof(divs) / sizeof(divs[0]); ++i)
        {
            uint32_t ticks = base / divs[i] / sample_rate;
            if (ticks >= 2UL && ticks <= 65536UL)
            {
                tim2_psc_ = static_cast<uint16_t>(i);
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

        g_active_ch32_rx_driver = this;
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

        ADC_SoftwareStartConvCmd(ADC1, ENABLE);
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
        TIM_Cmd(TIM2, DISABLE);
        ADC_SoftwareStartConvCmd(ADC1, DISABLE);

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
            tail = (tail + 1) & kCh32RxRingMask;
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
        return (head - tail) & kCh32RxRingMask;
    }

    void deinit() override
    {
        if (running_)
        {
            stop();
        }

        if (initialized_)
        {
            ADC_Cmd(ADC1, DISABLE);
            ADC_DeInit(ADC1);
            TIM_Cmd(TIM2, DISABLE);

            GPIO_InitTypeDef gpio;
            gpio.GPIO_Pin = GPIO_Pin_2;
            gpio.GPIO_Mode = GPIO_Mode_IN_FLOATING;
            gpio.GPIO_Speed = GPIO_Speed_2MHz;
            GPIO_Init(GPIOA, &gpio);

            if (g_active_ch32_rx_driver == this)
            {
                g_active_ch32_rx_driver = nullptr;
            }
            initialized_ = false;
        }
    }

    /* TIM2 update ISR: sample the running ADC conversion */
    inline void on_sample_tick_isr()
    {
        TIM_ClearFlag(TIM2, TIM_FLAG_Update);

        uint16_t raw = ADC_GetConversionValue(ADC1);
        csstv_sample_t sample = static_cast<csstv_sample_t>((static_cast<int16_t>(raw) - 512) << 6);

        uint8_t next_head = (head_ + 1) & kCh32RxRingMask;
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
    void configure_hardware()
    {
        /* PA2 = ADC channel 0 (analog input) */
        RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_ADC1, ENABLE);
        RCC_ADCCLKConfig(RCC_PCLK2_Div8);

        GPIO_InitTypeDef gpio;
        gpio.GPIO_Pin = GPIO_Pin_2;
        gpio.GPIO_Mode = GPIO_Mode_AIN;
        gpio.GPIO_Speed = GPIO_Speed_2MHz;
        GPIO_Init(GPIOA, &gpio);

        ADC_DeInit(ADC1);

        ADC_InitTypeDef adc;
        adc.ADC_Mode = ADC_Mode_Independent;
        adc.ADC_ScanConvMode = DISABLE;
        adc.ADC_ContinuousConvMode = ENABLE;
        adc.ADC_ExternalTrigConv = ADC_ExternalTrigConv_None;
        adc.ADC_DataAlign = ADC_DataAlign_Right;
        adc.ADC_NbrOfChannel = 1;
        ADC_Init(ADC1, &adc);

        ADC_RegularChannelConfig(ADC1, kCh32AdcChannel, 1, ADC_SampleTime_241Cycles);
        ADC_Cmd(ADC1, ENABLE);

        /* TIM2: sample-rate timebase with update interrupt */
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM2, ENABLE);
        TIM_TimeBaseInitTypeDef base;
        base.TIM_Prescaler = tim2_psc_;
        base.TIM_CounterMode = TIM_CounterMode_Up;
        base.TIM_Period = tim2_arr_;
        base.TIM_ClockDivision = TIM_CKD_DIV1;
        base.TIM_RepetitionCounter = 0;
        TIM_TimeBaseInit(TIM2, &base);
        TIM_ITConfig(TIM2, TIM_IT_Update, DISABLE);
        TIM_Cmd(TIM2, DISABLE);
    }

    bool initialized_;
    bool running_;
    uint16_t tim2_psc_;
    uint16_t tim2_arr_;

    volatile uint8_t head_;
    volatile uint8_t tail_;
    volatile uint16_t overruns_;
    csstv_sample_t ring_buffer_[kCh32RxRingSize];
};

extern "C" void csstv_ch32_tim2_rx_tick(void)
{
    if (g_active_ch32_rx_driver != nullptr)
    {
        g_active_ch32_rx_driver->on_sample_tick_isr();
    }
}

TxRxDriver *create_adc_rx_driver(void *driver_state, size_t driver_state_size)
{
    if (driver_state == nullptr || driver_state_size < sizeof(Ch32V003AdcRxDriver))
    {
        return nullptr;
    }
    return new (driver_state) Ch32V003AdcRxDriver();
}

} /* namespace csstv */

#endif /* CH32V003 && CSSTV_ENABLE_TXRX */


#if (defined(CH32V203) || defined(CH32V20x) || defined(CH32V208) || \
     defined(__CH32V20x__)) && CSSTV_ENABLE_TXRX

#include <ch32v20x.h>
#include <new>

namespace csstv {

/*
 * CH32V203 / CH32V208 ADC RX Driver (WCH EVT ch32v20x SPL)
 *
 * - ADC1 runs in continuous single-channel mode (default channel 0 = PA0).
 * - TIM2 update interrupt paced at sample_rate reads the latest conversion.
 * - Shares TIM2's update IRQ with the PWM TX driver: run TX or RX, not both.
 *
 * Requires the EVT ch32v20x peripheral library and a build define such as
 * -DCH32V203 or -DCH32V20x.
 */
static constexpr size_t kCh32V20xRxRingSize = 64;
static constexpr size_t kCh32V20xRxRingMask = kCh32V20xRxRingSize - 1;
static constexpr uint8_t kCh32V20xAdcChannel = ADC_Channel_0; /* PA0 */

class Ch32V20xAdcRxDriver;

static Ch32V20xAdcRxDriver *g_active_ch32v20x_rx_driver = nullptr;

class Ch32V20xAdcRxDriver : public TxRxDriver
{
public:
    Ch32V20xAdcRxDriver()
        : initialized_(false),
          running_(false),
          tim2_psc_(0),
          tim2_arr_(0),
          head_(0),
          tail_(0),
          overruns_(0)
    {
    }

    ~Ch32V20xAdcRxDriver() override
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

        if (sample_rate < 1000 || sample_rate > 48000)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        if (g_active_ch32v20x_rx_driver != nullptr &&
            g_active_ch32v20x_rx_driver != this)
        {
            return CSSTV_ERROR_BUSY;
        }

        const uint32_t base = SystemCoreClock;

        /* TIM2 sample tick: pick prescaler so ARR fits in 16 bits */
        static const uint16_t divs[] = {1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024};
        bool found = false;
        for (size_t i = 0; i < sizeof(divs) / sizeof(divs[0]); ++i)
        {
            uint32_t ticks = base / divs[i] / sample_rate;
            if (ticks >= 2UL && ticks <= 65536UL)
            {
                tim2_psc_ = static_cast<uint16_t>(i);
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

        g_active_ch32v20x_rx_driver = this;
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

        ADC_SoftwareStartConvCmd(ADC1, ENABLE);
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
        TIM_Cmd(TIM2, DISABLE);
        ADC_SoftwareStartConvCmd(ADC1, DISABLE);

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
            tail = (tail + 1) & kCh32V20xRxRingMask;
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
        return (head - tail) & kCh32V20xRxRingMask;
    }

    void deinit() override
    {
        if (running_)
        {
            stop();
        }

        if (initialized_)
        {
            ADC_Cmd(ADC1, DISABLE);
            ADC_DeInit(ADC1);
            TIM_Cmd(TIM2, DISABLE);

            GPIO_InitTypeDef gpio;
            gpio.GPIO_Pin = GPIO_Pin_0;
            gpio.GPIO_Mode = GPIO_Mode_IN_FLOATING;
            gpio.GPIO_Speed = GPIO_Speed_2MHz;
            GPIO_Init(GPIOA, &gpio);

            if (g_active_ch32v20x_rx_driver == this)
            {
                g_active_ch32v20x_rx_driver = nullptr;
            }
            initialized_ = false;
        }
    }

    /* TIM2 update ISR: sample the running ADC conversion */
    inline void on_sample_tick_isr()
    {
        TIM_ClearFlag(TIM2, TIM_FLAG_Update);

        uint16_t raw = ADC_GetConversionValue(ADC1);
        csstv_sample_t sample = static_cast<csstv_sample_t>((static_cast<int16_t>(raw) - 512) << 6);

        uint8_t next_head = (head_ + 1) & kCh32V20xRxRingMask;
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
    void configure_hardware()
    {
        /* PA0 = ADC channel 0 (analog input) */
        RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_ADC1, ENABLE);
        RCC_ADCCLKConfig(RCC_PCLK2_Div8);

        GPIO_InitTypeDef gpio;
        gpio.GPIO_Pin = GPIO_Pin_0;
        gpio.GPIO_Mode = GPIO_Mode_AIN;
        gpio.GPIO_Speed = GPIO_Speed_2MHz;
        GPIO_Init(GPIOA, &gpio);

        ADC_DeInit(ADC1);

        ADC_InitTypeDef adc;
        adc.ADC_Mode = ADC_Mode_Independent;
        adc.ADC_ScanConvMode = DISABLE;
        adc.ADC_ContinuousConvMode = ENABLE;
        adc.ADC_ExternalTrigConv = ADC_ExternalTrigConv_None;
        adc.ADC_DataAlign = ADC_DataAlign_Right;
        adc.ADC_NbrOfChannel = 1;
        adc.ADC_OutputBuffer = ENABLE;
        ADC_Init(ADC1, &adc);

        ADC_RegularChannelConfig(ADC1, kCh32V20xAdcChannel, 1, ADC_SampleTime_55Cycles5);
        ADC_Cmd(ADC1, ENABLE);

        /* TIM2: sample-rate timebase with update interrupt */
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM2, ENABLE);
        TIM_TimeBaseInitTypeDef base;
        base.TIM_Prescaler = tim2_psc_;
        base.TIM_CounterMode = TIM_CounterMode_Up;
        base.TIM_Period = tim2_arr_;
        base.TIM_ClockDivision = TIM_CKD_DIV1;
        base.TIM_RepetitionCounter = 0;
        TIM_TimeBaseInit(TIM2, &base);
        TIM_ITConfig(TIM2, TIM_IT_Update, DISABLE);
        TIM_Cmd(TIM2, DISABLE);
    }

    bool initialized_;
    bool running_;
    uint16_t tim2_psc_;
    uint16_t tim2_arr_;

    volatile uint8_t head_;
    volatile uint8_t tail_;
    volatile uint16_t overruns_;
    csstv_sample_t ring_buffer_[kCh32V20xRxRingSize];
};

extern "C" void csstv_ch32v20x_tim2_rx_tick(void)
{
    if (g_active_ch32v20x_rx_driver != nullptr)
    {
        g_active_ch32v20x_rx_driver->on_sample_tick_isr();
    }
}

TxRxDriver *create_adc_rx_driver(void *driver_state, size_t driver_state_size)
{
    if (driver_state == nullptr || driver_state_size < sizeof(Ch32V20xAdcRxDriver))
    {
        return nullptr;
    }
    return new (driver_state) Ch32V20xAdcRxDriver();
}

} /* namespace csstv */

#endif /* CH32V20x && CSSTV_ENABLE_TXRX */


#if (defined(CH32V307) || defined(CH32V30x) || defined(CH32V305) || \
     defined(__CH32V30x__)) && CSSTV_ENABLE_TXRX

#include <ch32v30x.h>
#include <new>

namespace csstv {

/*
 * CH32V307 / CH32V305 ADC RX Driver (WCH EVT ch32v30x SPL)
 *
 * - ADC1 runs in continuous single-channel mode (default channel 0 = PA0).
 * - TIM2 update interrupt paced at sample_rate reads the latest conversion.
 * - Shares TIM2's update IRQ with the PWM TX driver: run TX or RX, not both.
 *
 * Requires the EVT ch32v30x peripheral library and a build define such as
 * -DCH32V307 or -DCH32V30x.
 */
static constexpr size_t kCh32V30xRxRingSize = 64;
static constexpr size_t kCh32V30xRxRingMask = kCh32V30xRxRingSize - 1;
static constexpr uint8_t kCh32V30xAdcChannel = ADC_Channel_0; /* PA0 */

class Ch32V30xAdcRxDriver;

static Ch32V30xAdcRxDriver *g_active_ch32v30x_rx_driver = nullptr;

class Ch32V30xAdcRxDriver : public TxRxDriver
{
public:
    Ch32V30xAdcRxDriver()
        : initialized_(false),
          running_(false),
          tim2_psc_(0),
          tim2_arr_(0),
          head_(0),
          tail_(0),
          overruns_(0)
    {
    }

    ~Ch32V30xAdcRxDriver() override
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

        if (sample_rate < 1000 || sample_rate > 48000)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        if (g_active_ch32v30x_rx_driver != nullptr &&
            g_active_ch32v30x_rx_driver != this)
        {
            return CSSTV_ERROR_BUSY;
        }

        const uint32_t base = SystemCoreClock;

        /* TIM2 sample tick: pick prescaler so ARR fits in 16 bits */
        static const uint16_t divs[] = {1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024};
        bool found = false;
        for (size_t i = 0; i < sizeof(divs) / sizeof(divs[0]); ++i)
        {
            uint32_t ticks = base / divs[i] / sample_rate;
            if (ticks >= 2UL && ticks <= 65536UL)
            {
                tim2_psc_ = static_cast<uint16_t>(i);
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

        g_active_ch32v30x_rx_driver = this;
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

        ADC_SoftwareStartConvCmd(ADC1, ENABLE);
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
        TIM_Cmd(TIM2, DISABLE);
        ADC_SoftwareStartConvCmd(ADC1, DISABLE);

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
            tail = (tail + 1) & kCh32V30xRxRingMask;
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
        return (head - tail) & kCh32V30xRxRingMask;
    }

    void deinit() override
    {
        if (running_)
        {
            stop();
        }

        if (initialized_)
        {
            ADC_Cmd(ADC1, DISABLE);
            ADC_DeInit(ADC1);
            TIM_Cmd(TIM2, DISABLE);

            GPIO_InitTypeDef gpio;
            gpio.GPIO_Pin = GPIO_Pin_0;
            gpio.GPIO_Mode = GPIO_Mode_IN_FLOATING;
            gpio.GPIO_Speed = GPIO_Speed_2MHz;
            GPIO_Init(GPIOA, &gpio);

            if (g_active_ch32v30x_rx_driver == this)
            {
                g_active_ch32v30x_rx_driver = nullptr;
            }
            initialized_ = false;
        }
    }

    /* TIM2 update ISR: sample the running ADC conversion */
    inline void on_sample_tick_isr()
    {
        TIM_ClearFlag(TIM2, TIM_FLAG_Update);

        uint16_t raw = ADC_GetConversionValue(ADC1);
        csstv_sample_t sample = static_cast<csstv_sample_t>((static_cast<int16_t>(raw) - 512) << 6);

        uint8_t next_head = (head_ + 1) & kCh32V30xRxRingMask;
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
    void configure_hardware()
    {
        /* PA0 = ADC channel 0 (analog input) */
        RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_ADC1, ENABLE);
        RCC_ADCCLKConfig(RCC_PCLK2_Div8);

        GPIO_InitTypeDef gpio;
        gpio.GPIO_Pin = GPIO_Pin_0;
        gpio.GPIO_Mode = GPIO_Mode_AIN;
        gpio.GPIO_Speed = GPIO_Speed_2MHz;
        GPIO_Init(GPIOA, &gpio);

        ADC_DeInit(ADC1);

        ADC_InitTypeDef adc;
        adc.ADC_Mode = ADC_Mode_Independent;
        adc.ADC_ScanConvMode = DISABLE;
        adc.ADC_ContinuousConvMode = ENABLE;
        adc.ADC_ExternalTrigConv = ADC_ExternalTrigConv_None;
        adc.ADC_DataAlign = ADC_DataAlign_Right;
        adc.ADC_NbrOfChannel = 1;
        adc.ADC_OutputBuffer = ENABLE;
        ADC_Init(ADC1, &adc);

        ADC_RegularChannelConfig(ADC1, kCh32V30xAdcChannel, 1, ADC_SampleTime_55Cycles5);
        ADC_Cmd(ADC1, ENABLE);

        /* TIM2: sample-rate timebase with update interrupt */
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM2, ENABLE);
        TIM_TimeBaseInitTypeDef base;
        base.TIM_Prescaler = tim2_psc_;
        base.TIM_CounterMode = TIM_CounterMode_Up;
        base.TIM_Period = tim2_arr_;
        base.TIM_ClockDivision = TIM_CKD_DIV1;
        base.TIM_RepetitionCounter = 0;
        TIM_TimeBaseInit(TIM2, &base);
        TIM_ITConfig(TIM2, TIM_IT_Update, DISABLE);
        TIM_Cmd(TIM2, DISABLE);
    }

    bool initialized_;
    bool running_;
    uint16_t tim2_psc_;
    uint16_t tim2_arr_;

    volatile uint8_t head_;
    volatile uint8_t tail_;
    volatile uint16_t overruns_;
    csstv_sample_t ring_buffer_[kCh32V30xRxRingSize];
};

extern "C" void csstv_ch32v30x_tim2_rx_tick(void)
{
    if (g_active_ch32v30x_rx_driver != nullptr)
    {
        g_active_ch32v30x_rx_driver->on_sample_tick_isr();
    }
}

TxRxDriver *create_adc_rx_driver(void *driver_state, size_t driver_state_size)
{
    if (driver_state == nullptr || driver_state_size < sizeof(Ch32V30xAdcRxDriver))
    {
        return nullptr;
    }
    return new (driver_state) Ch32V30xAdcRxDriver();
}

} /* namespace csstv */

#endif /* CH32V30x && CSSTV_ENABLE_TXRX */

