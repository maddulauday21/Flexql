cmake_minimum_required(VERSION 3.14)
project(FlexQL LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/bin)

# Enable aggressive optimizations for auto-vectorization
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O3 -march=native")

# ---- Common sources (shared by server) ----
set(COMMON_SOURCES
    src/network/protocol.cpp
    src/parser/tokenizer.cpp
    src/parser/parser.cpp
    src/storage/storage.cpp
    src/index/bptree.cpp
    src/cache/cache.cpp
    src/expiration/expiration.cpp
    src/concurrency/thread_pool.cpp
    src/query/executor.cpp
)

# ---- Server ----
add_executable(flexql-server
    src/server/server.cpp
    ${COMMON_SOURCES}
)
target_include_directories(flexql-server PRIVATE include)
target_link_libraries(flexql-server PRIVATE pthread)

# ---- Client ----
add_executable(flexql-client
    src/client/client.cpp
    src/client/flexql_api.cpp
    src/network/protocol.cpp
)
target_include_directories(flexql-client PRIVATE include)
target_link_libraries(flexql-client PRIVATE pthread)

# ---- Test program (API usage example) ----
add_executable(flexql-test
    tests/test_main.cpp
    src/client/flexql_api.cpp
    src/network/protocol.cpp
)
target_include_directories(flexql-test PRIVATE include)
target_link_libraries(flexql-test PRIVATE pthread)

# ---- Benchmark ----
add_executable(flexql-benchmark
    tests/benchmark.cpp
    src/client/flexql_api.cpp
    src/network/protocol.cpp
)
target_include_directories(flexql-benchmark PRIVATE include)
target_link_libraries(flexql-benchmark PRIVATE pthread)

# ---- TA Benchmark (official) ----
add_executable(flexql-ta-benchmark
    tests/benchmark_flexql.cpp
    src/client/flexql_api.cpp
    src/network/protocol.cpp
)
target_include_directories(flexql-ta-benchmark PRIVATE include)
target_link_libraries(flexql-ta-benchmark PRIVATE pthread)

# ---- Custom Benchmark ----
add_executable(flexql-custom-bench
    flexql_bench/benchmark_flexql.cpp
    src/client/flexql_api.cpp
    src/network/protocol.cpp
)
target_include_directories(flexql-custom-bench PRIVATE include)
target_link_libraries(flexql-custom-bench PRIVATE pthread)
target_include_directories(flexql-custom-bench PRIVATE include/common src)

