#include "robot.h"

namespace csstv {

namespace robot {

/*
 * Robot mode table. Timings are the Dayton/OK2MNM Robot specification
 * values: each entry's per-line duration reproduces the mode's nominal
 * transmission time.
 *
 *   BW8 : 160x120, 120 lines x (10 sync + 56 scan)      =  7.92 s (~8 s)
 *   BW12: 160x120, 120 lines x ( 7 sync + 93 scan)      = 12.0 s
 *   BW24: 320x240, 240 lines x (12 sync + 88 scan)      = 24.0 s
 *   BW36: 320x240, 240 lines x (12 sync +138 scan)      = 36.0 s
 *   C12 : 160x120, 120 lines x (7+0+60 + 3+0+30)        = 12.0 s
 *   C24 : 160x120, 120 lines x (9+3+88 + 2x(4.5+1.5+44))= 24.0 s
 *   C36 : 320x240, 240 lines x (9+3+88 + 4.5+1.5+44)    = 36.0 s
 *   C72 : 320x240, 240 lines x (9+3+138+2x(4.5+1.5+69)) = 72.0 s
 *
 * B&W VIS codes use the green-component variant of each triplet
 * (2, 6, 10, 14); the other variants decode to the same mode.
 */

#if CSSTV_ENCODER_MODE_ROBOT_BW8 || CSSTV_DECODER_MODE_ROBOT_BW8
const ModeParams kRobotBw8Params = {
    CSSTV_MODE_ROBOT_BW8,
    160U,
    120U,
    2U,
    false,
    false,
    10.0,
    0.0,
    56.0,
    0.0,
    0.0,
    0.0};
#endif

#if CSSTV_ENCODER_MODE_ROBOT_BW12 || CSSTV_DECODER_MODE_ROBOT_BW12
const ModeParams kRobotBw12Params = {
    CSSTV_MODE_ROBOT_BW12,
    160U,
    120U,
    6U,
    false,
    false,
    7.0,
    0.0,
    93.0,
    0.0,
    0.0,
    0.0};
#endif

#if CSSTV_ENCODER_MODE_ROBOT_BW24 || CSSTV_DECODER_MODE_ROBOT_BW24
const ModeParams kRobotBw24Params = {
    CSSTV_MODE_ROBOT_BW24,
    320U,
    240U,
    10U,
    false,
    false,
    12.0,
    0.0,
    88.0,
    0.0,
    0.0,
    0.0};
#endif

#if CSSTV_ENCODER_MODE_ROBOT_BW36 || CSSTV_DECODER_MODE_ROBOT_BW36
const ModeParams kRobotBw36Params = {
    CSSTV_MODE_ROBOT_BW36,
    320U,
    240U,
    14U,
    false,
    false,
    12.0,
    0.0,
    138.0,
    0.0,
    0.0,
    0.0};
#endif

#if CSSTV_ENCODER_MODE_ROBOT_C12 || CSSTV_DECODER_MODE_ROBOT_C12
const ModeParams kRobotC12Params = {
    CSSTV_MODE_ROBOT_C12,
    160U,
    120U,
    0U,
    true,
    true,
    7.0,
    0.0,
    60.0,
    30.0,
    3.0,
    0.0};
#endif

#if CSSTV_ENCODER_MODE_ROBOT_C24 || CSSTV_DECODER_MODE_ROBOT_C24
const ModeParams kRobotC24Params = {
    CSSTV_MODE_ROBOT_C24,
    160U,
    120U,
    4U,
    true,
    false,
    9.0,
    3.0,
    88.0,
    44.0,
    4.5,
    1.5};
#endif

#if CSSTV_ENCODER_MODE_ROBOT_C36 || CSSTV_DECODER_MODE_ROBOT_C36
const ModeParams kRobotC36Params = {
    CSSTV_MODE_ROBOT_C36,
    320U,
    240U,
    8U,
    true,
    true,
    9.0,
    3.0,
    88.0,
    44.0,
    4.5,
    1.5};
#endif

#if CSSTV_ENCODER_MODE_ROBOT_C72 || CSSTV_DECODER_MODE_ROBOT_C72
const ModeParams kRobotC72Params = {
    CSSTV_MODE_ROBOT_C72,
    320U,
    240U,
    12U,
    true,
    false,
    9.0,
    3.0,
    138.0,
    69.0,
    4.5,
    1.5};
#endif

} /* namespace robot */

} /* namespace csstv */
