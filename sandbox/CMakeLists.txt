add_executable(async_logger_main main.cpp)

set_target_properties(async_logger_main PROPERTIES
    CXX_EXTENSIONS OFF
)

target_link_libraries(async_logger_main PRIVATE
    async_logger::async_logger
    async_logger::warnings
)