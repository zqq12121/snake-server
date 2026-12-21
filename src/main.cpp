#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

#include "common/logger.h"
#include "game/game_server.h"

namespace {

std::atomic<bool> g_stop_requested{false};

void handleSignal(int) { g_stop_requested.store(true, std::memory_order_release); }

void printUsage(const char* prog) {
  std::cout << "Usage: " << prog << " [options]\n"
            << "Options:\n"
            << "  --host <ip>          Bind IP address (default: 0.0.0.0)\n"
            << "  --port <port>        Listen port (default: 9000)\n"
            << "  --io-threads <n>     Number of I/O reactor worker threads (default: 2)\n"
            << "  --tick-rate <hz>     Override game tick rate from config\n"
            << "  --no-aoi             Disable 9-grid AOI (for A/B bandwidth benchmarking)\n"
            << "  --log-level <level>  debug | info | warn | error (default: info)\n"
            << "  -h, --help           Show this help message\n";
}

}  // namespace

int main(int argc, char* argv[]) {
  std::signal(SIGPIPE, SIG_IGN);
  std::signal(SIGINT, handleSignal);
  std::signal(SIGTERM, handleSignal);

  snake::ServerOptions opts;

  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "-h" || arg == "--help") {
      printUsage(argv[0]);
      return 0;
    } else if (arg == "--host" && i + 1 < argc) {
      opts.host = argv[++i];
    } else if (arg == "--port" && i + 1 < argc) {
      opts.port = static_cast<uint16_t>(std::atoi(argv[++i]));
    } else if (arg == "--io-threads" && i + 1 < argc) {
      opts.io_threads = std::atoi(argv[++i]);
    } else if (arg == "--tick-rate" && i + 1 < argc) {
      opts.tick_rate_override = static_cast<uint16_t>(std::atoi(argv[++i]));
    } else if (arg == "--no-aoi") {
      opts.aoi_enabled = false;
    } else if (arg == "--log-level" && i + 1 < argc) {
      snake::Logger::instance().setLevel(snake::Logger::parseLevel(argv[++i]));
    } else {
      std::cerr << "Unknown or incomplete option: " << arg << "\n";
      printUsage(argv[0]);
      return 1;
    }
  }

  snake::GameServer server(opts);
  if (!server.start()) {
    LOG_ERROR("Failed to start GameServer");
    return 1;
  }

  while (!g_stop_requested.load(std::memory_order_acquire)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }

  LOG_INFO("Shutdown signal received, stopping server...");
  server.stop();
  return 0;
}
