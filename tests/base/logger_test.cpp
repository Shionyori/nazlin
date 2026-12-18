#include "base/logger.h"
#include "test_common.h"

#include <string>
#include <vector>

int main()
{
    std::vector<std::string> lines;
    Logger::setSink([&](const std::string& line) { lines.push_back(line); });

    // 默认级别 Info：Debug 被过滤，Info 及以上输出
    CHECK(Logger::level() == LogLevel::Info);

    LOG_DEBUG("test") << "hidden debug";
    LOG_INFO("test") << "hello " << 42;

    CHECK(lines.size() == 1);
    REQUIRE(lines.size() == 1);
    CHECK(contains(lines[0], "INFO"));
    CHECK(contains(lines[0], "[test]"));
    CHECK(contains(lines[0], "hello 42"));

    // 级别提高到 Error 后，Info/Warn 被过滤
    Logger::setLevel(LogLevel::Error);

    LOG_WARN("test") << "filtered warn";
    LOG_ERROR("test") << "boom";

    CHECK(lines.size() == 2);
    REQUIRE(lines.size() == 2);
    CHECK(contains(lines[1], "ERROR"));
    CHECK(contains(lines[1], "boom"));

    // 直接调 write 同样遵守级别过滤
    Logger::write(LogLevel::Warn, "test", "direct");
    CHECK(lines.size() == 2);

    // 恢复默认 sink（stderr）与默认级别，应当正常工作不崩
    Logger::setLevel(LogLevel::Info);
    Logger::setSink(nullptr);
    LOG_INFO("test") << "to stderr";

    return testFailureCount() == 0 ? 0 : 1;
}
