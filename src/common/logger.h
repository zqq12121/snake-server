#pragma once

#include <atomic>
#include <mutex>
#include <sstream>
#include <string>

namespace snake {

enum class LogLevel : int {
  kDebug = 0,
  kInfo = 1,
  kWarn = 2,
  kError = 3,
};

class Logger {
 public:
  static Logger& instance();

  void setLevel(LogLevel level);
  LogLevel level() const;
  static LogLevel parseLevel(const std::string& level_str);

  void log(LogLevel level, const char* file, int line, const std::string& msg);

 private:
  Logger() = default;

  std::atomic<int> level_{static_cast<int>(LogLevel::kInfo)};
  std::mutex mu_;
};

#define LOG_STREAM(lvl, expr)                                                   \
  do {                                                                          \
    if (static_cast<int>(lvl) >= static_cast<int>(::snake::Logger::instance().level())) { \
      std::ostringstream _oss;                                                  \
      _oss << expr;                                                             \
      ::snake::Logger::instance().log(lvl, __FILE__, __LINE__, _oss.str());     \
    }                                                                           \
  } while (0)

#define LOG_DEBUG(expr) LOG_STREAM(::snake::LogLevel::kDebug, expr)
#define LOG_INFO(expr) LOG_STREAM(::snake::LogLevel::kInfo, expr)
#define LOG_WARN(expr) LOG_STREAM(::snake::LogLevel::kWarn, expr)
#define LOG_ERROR(expr) LOG_STREAM(::snake::LogLevel::kError, expr)

}  // namespace snake
