add_executable(async_logger_tests
    log_level_tests.cpp
    message_tests.cpp
    log_tests.cpp
    queue_tests.cpp 
    formatter_tests.cpp
    buffer_tests.cpp
    sink_tests.cpp
    console_sink_tests.cpp
)

set_target_properties(async_logger_tests PROPERTIES
    CXX_EXTENSIONS OFF
)

target_link_libraries(async_logger_tests PRIVATE
    async_logger::async_logger
    async_logger::warnings
    GTest::gtest_main
)

include(GoogleTest)
gtest_discover_tests(async_logger_tests)