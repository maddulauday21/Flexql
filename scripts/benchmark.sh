#!/usr/bin/env bash
# ============================================================
#  FlexQL Benchmark Runner
#  Starts the server, runs the benchmark, tracks peak memory,
#  and saves full output to a results file.
# ============================================================

set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_DIR="$(dirname "$SCRIPT_DIR")"
BUILD_DIR="$PROJECT_DIR/build"
BIN_DIR="$BUILD_DIR/bin"

PORT=9001
NUM_ROWS=100000
NUM_QUERIES=1000
HOST="127.0.0.1"

usage() {
    echo "Usage: $0 [options]"
    echo "  -n, --rows N        Number of rows to insert (default $NUM_ROWS)"
    echo "  -q, --queries N     Number of point queries (default $NUM_QUERIES)"
    echo "  -p, --port PORT     Server port (default $PORT)"
    echo "  --10m               Shortcut for 10 million rows"
    echo "  --1m                Shortcut for 1 million rows"
    echo "  --help              Show this help"
    exit 0
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        -n|--rows)    NUM_ROWS="$2"; shift 2 ;;
        -q|--queries) NUM_QUERIES="$2"; shift 2 ;;
        -p|--port)    PORT="$2"; shift 2 ;;
        --10m)        NUM_ROWS=10000000; shift ;;
        --1m)         NUM_ROWS=1000000; shift ;;
        --help)       usage ;;
        *)            echo "Unknown option: $1"; usage ;;
    esac
done

# ---- Output file ----
TIMESTAMP=$(date +%Y%m%d_%H%M%S)
OUTPUT_FILE="$PROJECT_DIR/benchmark_${NUM_ROWS}_rows_${TIMESTAMP}.txt"

# tee to both terminal and file
exec > >(tee "$OUTPUT_FILE") 2>&1

echo "============================================================"
echo "  FlexQL Benchmark Runner"
echo "  Date:   $(date)"
echo "  Output: $OUTPUT_FILE"
echo "============================================================"
echo ""

# ---- Check binaries ----
if [[ ! -x "$BIN_DIR/flexql-server" ]] || [[ ! -x "$BIN_DIR/flexql-benchmark" ]]; then
    echo "Binaries not found. Building..."
    mkdir -p "$BUILD_DIR"

    # If build cache comes from a different machine/path, wipe and reconfigure.
    if [[ -f "$BUILD_DIR/CMakeCache.txt" ]]; then
        CACHED_SOURCE_DIR=$(grep '^CMAKE_HOME_DIRECTORY:INTERNAL=' "$BUILD_DIR/CMakeCache.txt" | cut -d'=' -f2- || true)
        if [[ -n "$CACHED_SOURCE_DIR" && "$CACHED_SOURCE_DIR" != "$PROJECT_DIR" ]]; then
            echo "Detected stale build cache from: $CACHED_SOURCE_DIR"
            echo "Recreating build directory for current path: $PROJECT_DIR"
            rm -rf "$BUILD_DIR"
            mkdir -p "$BUILD_DIR"
        fi
    fi

    cd "$BUILD_DIR"
    cmake -S "$PROJECT_DIR" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release > /dev/null 2>&1
    make -j"$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4)" > /dev/null 2>&1
    cd "$PROJECT_DIR"
    echo "Build complete."
fi

# ---- Kill any existing server on the port ----
if lsof -ti :"$PORT" > /dev/null 2>&1; then
    echo "Killing existing process on port $PORT..."
    kill $(lsof -ti :"$PORT") 2>/dev/null || true
    sleep 1
fi

# ---- Start server ----
echo "Starting FlexQL server on port $PORT..."
"$BIN_DIR/flexql-server" "$PORT" &
SERVER_PID=$!
sleep 1

if ! kill -0 "$SERVER_PID" 2>/dev/null; then
    echo "ERROR: Server failed to start"
    exit 1
fi
echo "Server running (PID $SERVER_PID)"

# ---- Memory monitor (background, writes to file silently) ----
MEM_LOG=$(mktemp)

(
    while kill -0 "$SERVER_PID" 2>/dev/null; do
        rss=$(ps -o rss= -p "$SERVER_PID" 2>/dev/null | tr -d ' ')
        if [[ -n "$rss" ]] && [[ "$rss" -gt 0 ]]; then
            echo "$rss" >> "$MEM_LOG"
        fi
        sleep 0.5
    done
) &
MEM_PID=$!

# ---- Run benchmark ----
echo ""
"$BIN_DIR/flexql-benchmark" \
    --host "$HOST" \
    --port "$PORT" \
    --rows "$NUM_ROWS" \
    --queries "$NUM_QUERIES"
BENCH_EXIT=$?

# ---- Stop memory monitor ----
kill "$MEM_PID" 2>/dev/null
wait "$MEM_PID" 2>/dev/null || true

# ---- Compute peak memory ----
PEAK_RSS_KB=0
if [[ -f "$MEM_LOG" ]] && [[ -s "$MEM_LOG" ]]; then
    PEAK_RSS_KB=$(sort -n "$MEM_LOG" | tail -1)
fi
rm -f "$MEM_LOG"

# ---- Stop server ----
echo ""
echo "Stopping server..."
kill "$SERVER_PID" 2>/dev/null
wait "$SERVER_PID" 2>/dev/null || true

# ---- Memory report ----
echo ""
echo "============================================================"
echo "  MEMORY FOOTPRINT"
echo "============================================================"
if [[ "$PEAK_RSS_KB" -gt 0 ]]; then
    PEAK_MB=$(echo "scale=2; $PEAK_RSS_KB / 1024" | bc)
    PEAK_GB=$(echo "scale=3; $PEAK_RSS_KB / 1048576" | bc)
    echo "  Peak server RSS:  ${PEAK_RSS_KB} KB  (${PEAK_MB} MB / ${PEAK_GB} GB)"
else
    echo "  Peak server RSS:  (could not measure)"
fi
echo "============================================================"
echo ""
echo "Full results saved to: $OUTPUT_FILE"

exit $BENCH_EXIT
