#include "test_framework.h"

#include "csstv.h"

void run_txrx_tests()
{
#if CSSTV_ENABLE_TXRX
    csstv_txrx_i2s_config_t config{};
    csstv_txrx_i2s_config_init(&config);

    CHECK(config.handle == nullptr);
    CHECK(config.bclk_gpio == CSSTV_TXRX_GPIO_DEFAULT);
    CHECK(config.ws_gpio == CSSTV_TXRX_GPIO_DEFAULT);
    CHECK(config.dout_gpio == CSSTV_TXRX_GPIO_DEFAULT);
    CHECK(config.din_gpio == CSSTV_TXRX_GPIO_DEFAULT);
    CHECK(config.mclk_gpio == CSSTV_TXRX_GPIO_DEFAULT);
    CHECK(config.dma_desc_num == 0U);
    CHECK(config.dma_frame_num == 0U);
    CHECK(config.timeout_ms == 0U);
    CHECK(config.invert_mclk == false);
    CHECK(config.invert_bclk == false);
    CHECK(config.invert_ws == false);

    csstv_txrx_t txrx{};

    CHECK(csstv_txrx_init_ex(
        &txrx,
        CSSTV_TXRX_DRIVER_I2S,
        0,
        48000U,
        256U,
        &config,
        1U) == CSSTV_ERROR_INVALID_ARGUMENT);

    /* Host builds have no I2S peripheral driver, so a valid config must
     * still fail cleanly with UNSUPPORTED_MODE rather than crashing. */
    CHECK(csstv_txrx_init_ex(
        &txrx,
        CSSTV_TXRX_DRIVER_I2S,
        0,
        48000U,
        256U,
        &config,
        sizeof(config)) == CSSTV_ERROR_UNSUPPORTED_MODE);

    csstv_txrx_deinit(&txrx);
#endif
}
