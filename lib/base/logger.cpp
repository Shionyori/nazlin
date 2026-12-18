#include "base/logger.h"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <thread>

namespace
{
std::mutex &sinkMutex()
{
    static std::mutex mutex;
    return mutex;
}

// 空 Sink 表示走默认输出（stderr）
Logger::Sink &sinkSlot()
{
    static Logger::Sink sink;
    return sink;
}

std::string formatTimestamp()
{
    using namespace std::chrono;

    const auto now = system_clock::now();
    const auto ms = duration_cast<milliseconds>(now.time_since_epoch()) % 1000;
    const std::time_t seconds = system_clock::to_time_t(now);

    std::tm tm{};
    localtime_r(&seconds, &tm);

    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d %02d:%02d:%02d.%03d",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec,
                  static_cast<int>(ms.count()));
    return buffer;
}

// std::thread::id 可能很长，取哈希低 20 位便于阅读
std::string threadLabel()
{
    const size_t hash = std::hash<std::thread::id>{}(std::this_thread::get_id());
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%05x", static_cast<unsigned>(hash & 0xfffff));
    return buffer;
}
} // namespace

std::atomic<int> Logger::level_{static_cast<int>(LogLevel::Info)};

void Logger::setLevel(LogLevel level) noexcept
{
    level_.store(static_cast<int>(level), std::memory_order_relaxed);
}

LogLevel Logger::level() noexcept
{
    return static_cast<LogLevel>(level_.load(std::memory_order_relaxed));
}

bool Logger::enabled(LogLevel level) noexcept
{
    return static_cast<int>(level) >= level_.load(std::memory_order_relaxed);
}

void Logger::setSink(Sink sink)
{
    std::lock_guard<std::mutex> lock(sinkMutex());
    sinkSlot() = std::move(sink);
}

const char *Logger::levelName(LogLevel level) noexcept
{
    switch (level)
    {
    case LogLevel::Debug:
        return "DEBUG";
    case LogLevel::Info:
        return "INFO";
    case LogLevel::Warn:
        return "WARN";
    case LogLevel::Error:
        return "ERROR";
    }
    return "UNKNOWN";
}

void Logger::write(LogLevel level, const char *module, const std::string &message)
{
    if (!enabled(level))
    {
        return;
    }

    std::string line;
    line.reserve(message.size() + 64);
    line += formatTimestamp();
    line += " [";
    line += threadLabel();
    line += "] ";
    line += levelName(level);
    line += " [";
    line += (module ? module : "");
    line += "] ";
    line += message;
    line += '\n';

    // 整行一次输出，避免多线程下同一条日志被拆开交错
    std::lock_guard<std::mutex> lock(sinkMutex());
    if (sinkSlot())
    {
        sinkSlot()(line);
    }
    else
    {
        std::fwrite(line.data(), 1, line.size(), stderr);
    }
}

LogStream::~LogStream()
{
    Logger::write(level_, module_, oss_.str());
}
