#pragma once

#include <atomic>
#include <functional>
#include <sstream>
#include <string>

enum class LogLevel
{
    Debug = 0,
    Info,
    Warn,
    Error,
};

class Logger
{
public:
    // Sink 表示数据流终点（相对于 Source），负责决定把日志输出到何处（控制台、文件、网络等）
    using Sink = std::function<void(const std::string &)>;

    static void setLevel(LogLevel level) noexcept;
    static LogLevel level() noexcept;
    static bool enabled(LogLevel level) noexcept;

    static void setSink(Sink sink);

    // 低于当前级别的消息会被丢弃
    static void write(LogLevel level, const char *module, const std::string &message);

    static const char *levelName(LogLevel level) noexcept;

private:
    static std::atomic<int> level_;
};

class LogStream
{
public:
    LogStream(LogLevel level, const char *module) : level_(level), module_(module) {}
    ~LogStream();

    LogStream(const LogStream &) = delete;
    LogStream &operator=(const LogStream &) = delete;

    template <typename T>
    LogStream &operator<<(const T &value)
    {
        oss_ << value;
        return *this;
    }

private:
    LogLevel level_;
    const char *module_;
    std::ostringstream oss_;
};

#define LOG_DEBUG(module) ::LogStream(::LogLevel::Debug, module)
#define LOG_INFO(module) ::LogStream(::LogLevel::Info, module)
#define LOG_WARN(module) ::LogStream(::LogLevel::Warn, module)
#define LOG_ERROR(module) ::LogStream(::LogLevel::Error, module)
