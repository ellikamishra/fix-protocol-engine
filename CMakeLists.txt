cmake_minimum_required(VERSION 3.16)
project(fix_engine VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Optimization flags for release builds
set(CMAKE_CXX_FLAGS_RELEASE "-O3 -DNDEBUG -march=native")

# --- Core library ---
add_library(fix_core STATIC
    src/fix_parser.cpp
    src/fix_message.cpp
    src/fix_session.cpp
    src/fix_engine.cpp
)
target_include_directories(fix_core PUBLIC include)

# --- Counterparty simulator ---
add_executable(fix_simulator
    src/simulator_main.cpp
    src/counterparty_simulator.cpp
)
target_link_libraries(fix_simulator PRIVATE fix_core)

# --- Engine client (connects to simulator) ---
add_executable(fix_client
    src/client_main.cpp
)
target_link_libraries(fix_client PRIVATE fix_core)

# --- Benchmark ---
add_executable(fix_bench
    bench/bench_parser.cpp
)
target_link_libraries(fix_bench PRIVATE fix_core)

# --- Tests ---
add_executable(fix_tests
    test/test_parser.cpp
    test/test_session.cpp
    test/test_main.cpp
)
target_link_libraries(fix_tests PRIVATE fix_core)
