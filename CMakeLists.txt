cmake_minimum_required(VERSION 3.25)
project(async_logger
    VERSION 1.0.0
    DESCRIPTION "Thread-safe asynchronous logger"
    LANGUAGES CXX
)

add_library(async_logger)
add_library(async_logger::async_logger ALIAS async_logger) 

add_library(async_logger_warnings INTERFACE)
add_library(async_logger::warnings ALIAS async_logger_warnings)

option(ASYNC_LOGGER_WERROR "Treat compiler warnings as errors" OFF) # Превращает предупреждения компилятора в ошибки

if(PROJECT_IS_TOP_LEVEL)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        target_compile_options(async_logger_warnings INTERFACE
            /W4
            /permissive-
            /utf-8
            /Zc:__cplusplus
            $<$<BOOL:${ASYNC_LOGGER_WERROR}>:/WX>
        )
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(async_logger_warnings INTERFACE
            -Wall
            -Wextra
            -Wpedantic
            -Wshadow
            -Wconversion
            -Wsign-conversion
            -Wnon-virtual-dtor
            -Woverloaded-virtual
            -Wformat=2
            $<$<BOOL:${ASYNC_LOGGER_WERROR}>:-Werror>
        )
    endif()
endif()

set(THREADS_PREFER_PTHREAD_FLAG TRUE) # -pthread вместо -lpthread на GCC/Clang
find_package(Threads REQUIRED)
set_target_properties(async_logger PROPERTIES
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)
target_link_libraries(async_logger 
    PRIVATE async_logger::warnings 
    PUBLIC Threads::Threads
)
target_sources(async_logger 
    PRIVATE 
        src/queue.cpp
        src/formatter.cpp
        src/buffer.cpp
        src/sink.cpp
        src/console_sink.cpp)
target_include_directories(async_logger PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_compile_features(async_logger PUBLIC cxx_std_20)



option(ASYNC_LOGGER_BUILD_TESTS "Build async_logger tests" ${PROJECT_IS_TOP_LEVEL}) # ${PROJECT_IS_TOP_LEVEL} - значение по умолчанию, которое будет true, если проект является верхнеуровневым 
if(ASYNC_LOGGER_BUILD_TESTS)
    find_package(GTest 1.14.0 REQUIRED)
    enable_testing()
    add_subdirectory(tests)
endif()

option(ASYNC_LOGGER_BUILD_SANDBOX "Build async_logger main" ${PROJECT_IS_TOP_LEVEL})
if(ASYNC_LOGGER_BUILD_SANDBOX)
    add_subdirectory(sandbox)
endif()