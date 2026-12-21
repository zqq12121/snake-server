#include "common/logger.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <iostream>

namespace snake {

namespace {

const char* levelName(LogLevel level) {
  switch (level) {
    case LogLevel::kDebug:
      return "DEBUG";
    case LogLevel::kInfo:
      return "INFO ";
    case LogLevel::kWarn:
      return "WARN ";
    case LogLevel::kError:
      return "ERROR";
  }
  return "INFO ";
}

const char* baseName(const char* path) {
  const char* slash = std::strrchr(path, '/');
  return slash ? slash + 1 : path;
}

}  // namespace

Logger& Logger::instance() {
  static Logger inst;
  return inst;
}

void Logger::setLevel(LogLevel level) {
  level_.store(static_cast<int>(level), std::memory_order_relaxed);
}

LogLevel Logger::level() const {
  return static_cast<LogLevel>(level_.load(std::memory_order_relaxed));
}

LogLevel Logger::parseLevel(const std::string& level_str) {
  std::string s = level_str;
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  if (s == "debug") return LogLevel::kDebug;
  if (s == "warn" || s == "warning") return LogLevel::kWarn;
  if (s == "error") return LogLevel::kError;
  return LogLevel::kInfo;
}

void Logger::log(LogLevel level, const char* file, int line, const std::string& msg) {
  using Clock = std::chrono::system_clock;
  auto now = Clock::now();
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
  std::time_t tt = Clock::to_time_t(now);
  std::tm tm_buf{};
  localtime_r(&tt, &tm_buf);

  char time_str[32];
  std::snprintf(time_str, sizeof(time_str), "%02d:%02d:%02d.%03d", tm_buf.tm_hour, tm_buf.tm_min,
                tm_buf.tm_sec, static_cast<int>(ms.count()));

  std::lock_guard<std::mutex> lock(mu_);
  std::cerr << "[" << time_str << "] [" << levelName(level) << "] [" << baseName(file) << ":"
            << line << "] " << msg << "\n";
}

}  // namespace snake
