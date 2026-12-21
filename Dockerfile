FROM ubuntu:24.04

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    cmake \
    python3 \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app
COPY . .

RUN python3 tools/config_pipeline.py \
      --csv-dir configs/csv \
      --out-header src/game/generated_config.h \
      --out-json configs/generated/game_config.json && \
    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && \
    cmake --build build -j && \
    ctest --test-dir build --output-on-failure

EXPOSE 9000
CMD ["./build/snake_server", "--port", "9000"]
