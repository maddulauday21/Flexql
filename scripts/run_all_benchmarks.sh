#!/usr/bin/env bash
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
REPORTS_DIR="$PROJECT_DIR/Reports"
BUILD_DIR="$PROJECT_DIR/build"
BIN_DIR="$BUILD_DIR/bin"

# Defaults (can be overridden: PORT=9000 ROWS_1M=1000000 ROWS_10M=10000000 ./scripts/run_all_benchmarks.sh)
PORT="${PORT:-9000}"
ROWS_1M="${ROWS_1M:-1000000}"
ROWS_10M="${ROWS_10M:-10000000}"

SERVER_PID=""

cleanup() {
  if [[ -n "${SERVER_PID}" ]] && kill -0 "${SERVER_PID}" 2>/dev/null; then
    kill "${SERVER_PID}" 2>/dev/null || true
    wait "${SERVER_PID}" 2>/dev/null || true
  fi
}
trap cleanup EXIT

stop_existing_servers() {
  # Stop any previously running FlexQL servers to avoid bind conflicts.
  pkill -f "flexql-server" 2>/dev/null || true
  # Give the OS a moment to release resources.
  sleep 1
}

wait_for_server_start() {
  local log_file="$1"
  local max_wait_sec=10
  local waited=0

  while [[ $waited -lt $max_wait_sec ]]; do
    if ! kill -0 "$SERVER_PID" 2>/dev/null; then
      echo "ERROR: server process exited early."
      echo "Server log ($log_file):"
      tail -n 50 "$log_file" 2>/dev/null || true
      exit 1
    fi

    # Check if server socket is listening on requested port.
    if ss -ltn 2>/dev/null | grep -q ":${PORT} "; then
      return 0
    fi

    sleep 1
    waited=$((waited + 1))
  done

  echo "ERROR: server did not start listening on port ${PORT} within ${max_wait_sec}s."
  echo "Server log ($log_file):"
  tail -n 50 "$log_file" 2>/dev/null || true
  exit 1
}

run_one_benchmark() {
  local rows="$1"
  local report_file="$2"
  local server_log="$3"

  echo "============================================================"
  echo "Running benchmark for ${rows} rows"
  echo "Report: ${report_file}"
  echo "============================================================"

  stop_existing_servers

  "$BIN_DIR/flexql-server" "$PORT" >"$server_log" 2>&1 &
  SERVER_PID=$!
  wait_for_server_start "$server_log"

  set +e
  "$BIN_DIR/flexql-benchmark" -p "$PORT" -n "$rows" 2>&1 | tee "$report_file"
  local bench_rc=${PIPESTATUS[0]}
  set -e

  kill "$SERVER_PID" 2>/dev/null || true
  wait "$SERVER_PID" 2>/dev/null || true
  SERVER_PID=""

  if [[ $bench_rc -ne 0 ]]; then
    echo "ERROR: benchmark failed for rows=${rows} (exit=${bench_rc})"
    echo "Check server log: $server_log"
    exit "$bench_rc"
  fi

  echo "Completed rows=${rows}"
  echo
}

echo "Project: $PROJECT_DIR"
mkdir -p "$REPORTS_DIR"

# If build cache comes from a different machine/path, wipe and reconfigure.
if [[ -f "$BUILD_DIR/CMakeCache.txt" ]]; then
  CACHED_SOURCE_DIR=$(grep '^CMAKE_HOME_DIRECTORY:INTERNAL=' "$BUILD_DIR/CMakeCache.txt" | cut -d'=' -f2- || true)
  if [[ -n "$CACHED_SOURCE_DIR" && "$CACHED_SOURCE_DIR" != "$PROJECT_DIR" ]]; then
    echo "Detected stale build cache from: $CACHED_SOURCE_DIR"
    echo "Recreating build directory for current path: $PROJECT_DIR"
    rm -rf "$BUILD_DIR"
  fi
fi

# Build
cmake -S "$PROJECT_DIR" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD_DIR" -j"$(nproc)"

# Run sequence: 1M then 10M
run_one_benchmark "$ROWS_1M" "$REPORTS_DIR/one_million_report.txt" "/tmp/flexql_server_1m.log"
run_one_benchmark "$ROWS_10M" "$REPORTS_DIR/ten_million_report.txt" "/tmp/flexql_server_10m.log"

echo "All benchmarks completed successfully."
echo "Reports generated:"
echo "  - $REPORTS_DIR/one_million_report.txt"
echo "  - $REPORTS_DIR/ten_million_report.txt"
