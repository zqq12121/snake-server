#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

BUILD_TYPE="Debug"
ENABLE_ASAN="ON"
RUN_E2E="OFF"

while [[ $# -gt 0 ]]; do
  case "$1" in
    --release)
      BUILD_TYPE="Release"
      ENABLE_ASAN="OFF"
      shift
      ;;
    --e2e)
      RUN_E2E="ON"
      shift
      ;;
    *)
      echo "Usage: $0 [--release] [--e2e]"
      exit 1
      ;;
  esac
done

# Auto-detect cmake (PATH first, then CLion bundled CMake on macOS)
if command -v cmake >/dev/null 2>&1; then
  CMAKE_BIN="$(command -v cmake)"
elif [[ -x "/Applications/CLion.app/Contents/bin/cmake/mac/aarch64/bin/cmake" ]]; then
  CMAKE_BIN="/Applications/CLion.app/Contents/bin/cmake/mac/aarch64/bin/cmake"
elif [[ -x "/Applications/CLion.app/Contents/bin/cmake/mac/x64/bin/cmake" ]]; then
  CMAKE_BIN="/Applications/CLion.app/Contents/bin/cmake/mac/x64/bin/cmake"
else
  echo "ERROR: cmake not found in PATH or CLion bundle." >&2
  exit 1
fi

CTEST_BIN="$(dirname "$CMAKE_BIN")/ctest"

echo "[1/4] Validating CSV configs and generating C++ header..."
python3 tools/config_pipeline.py \
  --csv-dir configs/csv \
  --out-header src/game/generated_config.h \
  --out-json configs/generated/game_config.json

BUILD_DIR="build/${BUILD_TYPE}"
echo "[2/4] Configuring CMake (${BUILD_TYPE}, ASan=${ENABLE_ASAN})..."
"$CMAKE_BIN" -S . -B "$BUILD_DIR" \
  -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
  -DENABLE_ASAN="$ENABLE_ASAN" \
  -DBUILD_TESTS=ON

echo "[3/4] Building targets..."
"$CMAKE_BIN" --build "$BUILD_DIR" -j

echo "[4/4] Running unit tests..."
"$CTEST_BIN" --test-dir "$BUILD_DIR" --output-on-failure

if [[ "$RUN_E2E" == "ON" ]]; then
  echo "[E2E] Launching server and running 30-bot smoke load test..."
  "$BUILD_DIR/snake_server" --port 19100 --log-level info &
  SERVER_PID=$!
  trap 'kill -INT "$SERVER_PID" 2>/dev/null || true; wait "$SERVER_PID" 2>/dev/null || true' EXIT
  sleep 0.8
  python3 tools/load_test.py --host 127.0.0.1 --port 19100 --bots 30 --duration 5
  kill -INT "$SERVER_PID"
  wait "$SERVER_PID"
  trap - EXIT
fi

echo "Done! Server binary: $BUILD_DIR/snake_server"
