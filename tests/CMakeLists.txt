add_executable(csstv_tests
    test_main.cpp
    test_image.cpp
    test_modes.cpp
    test_pd_all_modes.cpp
    test_robot_all_modes.cpp
    test_encoder_lifecycle.cpp
    test_decoder_lifecycle.cpp
    test_txrx.cpp
)

target_include_directories(csstv_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/src/internal
    ${CMAKE_SOURCE_DIR}/src/modes
    ${CMAKE_SOURCE_DIR}/tests
)

target_link_libraries(csstv_tests PRIVATE csstv_lib)

add_test(NAME csstv_tests COMMAND csstv_tests)
