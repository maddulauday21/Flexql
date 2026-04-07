# FlexQL

FlexQL is a high-performance, in-memory SQL-like database engine implemented in C++17. Designed from the ground up to handle millions of rows with extreme efficiency, it addresses common bottlenecks in traditional row-oriented databases through a **hybrid columnar storage architecture** and advanced execution strategies.

## Key Features

- **Hybrid Columnar Engine**: Stores data column-wise to maximize cache locality and allow tight, vectorized loops over data arrays, significantly reducing cache misses and branch mispredictions.
- **High-Performance Query Execution**:
  - Late materialization: first filters row IDs, then fetches required columns.
  - Parallel CPU Bursting: queries returning `> 100,000` rows are chunked across all hardware cores globally dynamically.
  - Zero-Copy Serialized Framing: execution threads serialize tab-separated byte buffers directly into TCP packets, bypassing memory object materialization bottlenecks entirely.
  - Typed comparisons: avoids expensive string parsing on the hot path.
  - Multi-Index System: Hash indexes for `O(1)` equality lookups and Stack-tracked B+ trees ensuring non-degrading $O(\log n)$ ordered insertions.
  - Hash JOINs for efficient relationship queries (`O(n + m)`) instead of nested loops.
- **Multithreaded Server Architecture**: 
  - An isolated `ThreadPool` serves clients async, while a distinct backend `ScanPool` takes over heavy localized parallel analytics processing. 
  - Sharded `LRU Cache`: The query cache operates on 8 distinct locks (`std::shared_mutex`) preventing global lock contention previously seen in dense multithreaded workflows.

## Directory Structure

- `src/`: Core database engine, server, and client implementations.
- `include/`: Header files defining the APIs and data structures.
- `tests/`: Automated test suite and benchmarking programs.
- `build/bin/`: The directory where the compiled executables are placed.

## Prerequisites

- **C++ Compiler**: Must support C++17 (e.g., GCC 7+, Clang 5+, Apple Clang).
- **CMake**: Minimum version 3.14.
- **pthread**: Required for server threading.

## Building the Project

FlexQL uses CMake for its build system. To build all the executables, run the following commands from the project root:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

### Important for portability across systems

Do not commit the `build/` directory or generated binaries in `build/bin/`.
`CMake` generates absolute paths inside `build/` metadata, so moving/cloning the project to another machine requires a fresh configure:

```bash
rm -rf build
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

After building, the executables will be available in the `build/bin/` directory.

## Running the Application

### 1. Start the Server

Start the FlexQL background server first so that clients can connect to it.

```bash
cd build/bin/
./flexql-server
```

*(By default, the server listens for incoming connections on a predefined port, usually 8080 or 9000, depending on configuration).*

### 2. Connect via Client

Open a new terminal session, navigate to the `build/bin/` directory, and start the client application:

```bash
cd build/bin/
./flexql-client
```

Inside the interactive REPL, you can execute your SQL queries:
```sql
> CREATE TABLE users (id INT, name VARCHAR, age INT);
> INSERT INTO users VALUES (1, 'Alice', 25);
> SELECT id, name FROM users WHERE age = 25;
```

### 3. Running Benchmarks and Tests

To evaluate system performance (inserts and select throughput), run the included benchmark utilities. The 1 Million and 10 Million row test scripts should be run manually against an initialized server on the specified port.

#### Benchmarking 1 Million Rows:
Run the server in the background, sleep to let it initialize, run the benchmark against standard port 9005, and then kill the background server:
```bash
build/bin/flexql-server 9005 & sleep 1 && build/bin/flexql-benchmark -p 9005 -n 1000000; kill %1
```

#### Benchmarking 10 Million Rows & Saving Reports:
To pipe the benchmark output successfully to your terminal *and* to a text file simultaneously, use the `tee` utility:
```bash
build/bin/flexql-server 9000 & sleep 1 && build/bin/flexql-benchmark -p 9000 -n 10000000 | tee benchmark_report.txt; kill %1
```

## Internal Architecture Constraints & Design Choices

Per the design guidelines for peak performance:
- Vectorized inner loops with stride-1 memory access guarantee that the compiler's auto-vectorization (`-O3 -march=native`) applies efficiently.
- Uses `std::vector<T>` for each column, storing strongly-typed values instead of variants (`std::variant`).
- String interning effectively handles variable-length fields uniformly.
- Reconstructs row structures only immediately before dispatching them to the caller, circumventing unneeded runtime copying.

## To compile
```bash
# From the project root directory
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```
## For single client
```bash
# From the project root directory
./build/bin/flexql-server 9000

# In another terminal
# From the project root directory
./build/bin/flexql-client 127.0.0.1 9000
```

## For multiple clients
```bash
# Multiple clients (20 in parallel, Terminal 2)
# From the project root directory
seq 1 20 | xargs -I{} -P20 bash -c '
  {
    echo "SELECT 1;"
    echo ".quit"
  } | ./build/bin/flexql-client 127.0.0.1 9000 > /tmp/flexql_client_{}.log 2>&1

# Check multi-client results
grep -h "Connected to FlexQL server" /tmp/flexql_client_*.log | wc -l
grep -hE "Error:|Cannot connect" /tmp/flexql_client_*.log | wc -l
```

## To run Normal Bench marks:
```bash
# From the project root directory
# For default 100k rows
./scripts/benchmark.sh

# For 1 million rows
./scripts/benchmark.sh --1m

# For 10 million rows
./scripts/benchmark.sh --10m
```
## To run Git Bench marks:
```bash
# From the project root directory
# Default configuration gives 1 Million and 10 Million reports
./scripts/run_all_benchmarks.sh

# For customization:
ROWS_1M=1000 ROWS_10M=2000 PORT=9010 ./scripts/run_all_benchmarks.sh

# For Unit tests:
./build/bin/flexql-server 9000 >/tmp/flexql_server.log 2>&1 & SERVER_PID=$!; sleep 1; ./build/bin/flexql-custom-bench --unit-test; RC=$?; kill $SERVER_PID; wait $SERVER_PID 2>/dev/null || true
```