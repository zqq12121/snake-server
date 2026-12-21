cmake_minimum_required(VERSION 3.16)
project(snake_server VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(ENABLE_ASAN "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(BUILD_TESTS "Build unit tests" ON)

find_package(Threads REQUIRED)
find_package(Python3 COMPONENTS Interpreter)

add_library(snake_core STATIC
  src/common/logger.cpp
  src/net/buffer.cpp
  src/net/poller.cpp
  src/net/timing_wheel.cpp
  src/net/tcp_connection.cpp
  src/net/event_loop.cpp
  src/net/tcp_server.cpp
  src/protocol/codec.cpp
  src/game/aoi_grid.cpp
  src/game/game_world.cpp
  src/game/game_server.cpp
)

target_include_directories(snake_core PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(snake_core PUBLIC Threads::Threads)

target_compile_options(snake_core PRIVATE
  -Wall
  -Wextra
  -Wpedantic
  -Wno-unused-parameter
)

if(ENABLE_ASAN)
  target_compile_options(snake_core PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(snake_core PUBLIC -fsanitize=address,undefined)
endif()

add_executable(snake_server src/main.cpp)
target_link_libraries(snake_server PRIVATE snake_core)

if(Python3_FOUND)
  add_custom_target(gen_config
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/config_pipeline.py
            --csv-dir ${CMAKE_CURRENT_SOURCE_DIR}/configs/csv
            --out-header ${CMAKE_CURRENT_SOURCE_DIR}/src/game/generated_config.h
            --out-json ${CMAKE_CURRENT_SOURCE_DIR}/configs/generated/game_config.json
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Running config CSV validation and code generation pipeline"
  )
endif()

if(BUILD_TESTS)
  enable_testing()
  add_executable(snake_tests
    tests/test_main.cpp
  )
  target_link_libraries(snake_tests PRIVATE snake_core)
  target_compile_options(snake_tests PRIVATE -Wall -Wextra -Wpedantic)
  add_test(NAME snake_unit_tests COMMAND snake_tests)
endif()
