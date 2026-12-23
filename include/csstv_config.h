#ifndef CSSTV_CONFIG_H
#define CSSTV_CONFIG_H

/*
 * ============================================================================
 * Encoder modes
 *
 * Enabling any CSSTV_ENCODER_MODE_* automatically enables the encoder
 * (CSSTV_ENABLE_ENCODER). You do not need to set both.
 * ============================================================================
 */

#ifndef CSSTV_ENCODER_MODE_PD50
#define CSSTV_ENCODER_MODE_PD50 0
#endif

#ifndef CSSTV_ENCODER_MODE_PD90
#define CSSTV_ENCODER_MODE_PD90 0
#endif

#ifndef CSSTV_ENCODER_MODE_PD120
#define CSSTV_ENCODER_MODE_PD120 0
#endif

#ifndef CSSTV_ENCODER_MODE_PD160
#define CSSTV_ENCODER_MODE_PD160 0
#endif

#ifndef CSSTV_ENCODER_MODE_PD180
#define CSSTV_ENCODER_MODE_PD180 0
#endif

#ifndef CSSTV_ENCODER_MODE_PD240
#define CSSTV_ENCODER_MODE_PD240 0
#endif

#ifndef CSSTV_ENCODER_MODE_PD290
#define CSSTV_ENCODER_MODE_PD290 0
#endif

#ifndef CSSTV_ENCODER_MODE_ROBOT_BW8
#define CSSTV_ENCODER_MODE_ROBOT_BW8 0
#endif

#ifndef CSSTV_ENCODER_MODE_ROBOT_BW12
#define CSSTV_ENCODER_MODE_ROBOT_BW12 0
#endif

#ifndef CSSTV_ENCODER_MODE_ROBOT_BW24
#define CSSTV_ENCODER_MODE_ROBOT_BW24 0
#endif

#ifndef CSSTV_ENCODER_MODE_ROBOT_BW36
#define CSSTV_ENCODER_MODE_ROBOT_BW36 0
#endif

#ifndef CSSTV_ENCODER_MODE_ROBOT_C12
#define CSSTV_ENCODER_MODE_ROBOT_C12 0
#endif

#ifndef CSSTV_ENCODER_MODE_ROBOT_C24
#define CSSTV_ENCODER_MODE_ROBOT_C24 0
#endif

#ifndef CSSTV_ENCODER_MODE_ROBOT_C36
#define CSSTV_ENCODER_MODE_ROBOT_C36 0
#endif

#ifndef CSSTV_ENCODER_MODE_ROBOT_C72
#define CSSTV_ENCODER_MODE_ROBOT_C72 0
#endif

#if CSSTV_ENCODER_MODE_PD50 || CSSTV_ENCODER_MODE_PD90 || CSSTV_ENCODER_MODE_PD120 || \
    CSSTV_ENCODER_MODE_PD160 || CSSTV_ENCODER_MODE_PD180 || CSSTV_ENCODER_MODE_PD240 || \
    CSSTV_ENCODER_MODE_PD290 || CSSTV_ENCODER_MODE_ROBOT_BW8 || \
    CSSTV_ENCODER_MODE_ROBOT_BW12 || CSSTV_ENCODER_MODE_ROBOT_BW24 || \
    CSSTV_ENCODER_MODE_ROBOT_BW36 || CSSTV_ENCODER_MODE_ROBOT_C12 || \
    CSSTV_ENCODER_MODE_ROBOT_C24 || CSSTV_ENCODER_MODE_ROBOT_C36 || \
    CSSTV_ENCODER_MODE_ROBOT_C72
#undef CSSTV_ENABLE_ENCODER
#define CSSTV_ENABLE_ENCODER 1
#endif

#ifndef CSSTV_ENABLE_ENCODER
#define CSSTV_ENABLE_ENCODER 0
#endif


/*
 * ============================================================================
 * Decoder modes
 *
 * Enabling any CSSTV_DECODER_MODE_* automatically enables the decoder
 * (CSSTV_ENABLE_DECODER). You do not need to set both.
 * ============================================================================
 */

#ifndef CSSTV_DECODER_MODE_PD50
#define CSSTV_DECODER_MODE_PD50 0
#endif

#ifndef CSSTV_DECODER_MODE_PD90
#define CSSTV_DECODER_MODE_PD90 0
#endif

#ifndef CSSTV_DECODER_MODE_PD120
#define CSSTV_DECODER_MODE_PD120 0
#endif

#ifndef CSSTV_DECODER_MODE_PD160
#define CSSTV_DECODER_MODE_PD160 0
#endif

#ifndef CSSTV_DECODER_MODE_PD180
#define CSSTV_DECODER_MODE_PD180 0
#endif

#ifndef CSSTV_DECODER_MODE_PD240
#define CSSTV_DECODER_MODE_PD240 0
#endif

#ifndef CSSTV_DECODER_MODE_PD290
#define CSSTV_DECODER_MODE_PD290 0
#endif

#ifndef CSSTV_DECODER_MODE_ROBOT_BW8
#define CSSTV_DECODER_MODE_ROBOT_BW8 0
#endif

#ifndef CSSTV_DECODER_MODE_ROBOT_BW12
#define CSSTV_DECODER_MODE_ROBOT_BW12 0
#endif

#ifndef CSSTV_DECODER_MODE_ROBOT_BW24
#define CSSTV_DECODER_MODE_ROBOT_BW24 0
#endif

#ifndef CSSTV_DECODER_MODE_ROBOT_BW36
#define CSSTV_DECODER_MODE_ROBOT_BW36 0
#endif

#ifndef CSSTV_DECODER_MODE_ROBOT_C12
#define CSSTV_DECODER_MODE_ROBOT_C12 0
#endif

#ifndef CSSTV_DECODER_MODE_ROBOT_C24
#define CSSTV_DECODER_MODE_ROBOT_C24 0
#endif

#ifndef CSSTV_DECODER_MODE_ROBOT_C36
#define CSSTV_DECODER_MODE_ROBOT_C36 0
#endif

#ifndef CSSTV_DECODER_MODE_ROBOT_C72
#define CSSTV_DECODER_MODE_ROBOT_C72 0
#endif

#if CSSTV_DECODER_MODE_PD50 || CSSTV_DECODER_MODE_PD90 || CSSTV_DECODER_MODE_PD120 || \
    CSSTV_DECODER_MODE_PD160 || CSSTV_DECODER_MODE_PD180 || CSSTV_DECODER_MODE_PD240 || \
    CSSTV_DECODER_MODE_PD290 || CSSTV_DECODER_MODE_ROBOT_BW8 || \
    CSSTV_DECODER_MODE_ROBOT_BW12 || CSSTV_DECODER_MODE_ROBOT_BW24 || \
    CSSTV_DECODER_MODE_ROBOT_BW36 || CSSTV_DECODER_MODE_ROBOT_C12 || \
    CSSTV_DECODER_MODE_ROBOT_C24 || CSSTV_DECODER_MODE_ROBOT_C36 || \
    CSSTV_DECODER_MODE_ROBOT_C72
#undef CSSTV_ENABLE_DECODER
#define CSSTV_ENABLE_DECODER 1
#endif

#ifndef CSSTV_ENABLE_DECODER
#define CSSTV_ENABLE_DECODER 0
#endif


/*
 * ============================================================================
 * Static encoder storage
 * ============================================================================
 */

#ifndef CSSTV_ENCODER_STORAGE_SIZE
#define CSSTV_ENCODER_STORAGE_SIZE 512U
#endif

/*
 * ============================================================================
 * Static decoder storage
 * ============================================================================
 */

#ifndef CSSTV_DECODER_STORAGE_SIZE
#define CSSTV_DECODER_STORAGE_SIZE 4096U
#endif


/*
 * ============================================================================
 * TX/RX (Embedded Audio I/O)
 * ============================================================================
 */

#ifndef CSSTV_ENABLE_TXRX
#define CSSTV_ENABLE_TXRX 0
#endif

/*
 * ============================================================================
 * Debug
 * ============================================================================
 */

#ifndef CSSTV_ENABLE_ASSERT
#define CSSTV_ENABLE_ASSERT 0
#endif

#ifndef CSSTV_ENABLE_DEBUG
#define CSSTV_ENABLE_DEBUG 0
#endif


#endif /* CSSTV_CONFIG_H */
