#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <vector>

class HttpRequest {
public:
    enum class Method {
        Invalid,
        GET,
        POST,
        PUT,
        DELETE,
        HEAD,
    };

    enum class Version {
        Unknown,
        HTTP_1_0,
        HTTP_1_1,
    };

    enum class ContentLengthResult {
        Absent,
        Valid,
        Invalid,
        TooLarge,
    };

    // 单个请求体的最大字节数，用于防御超大 Content-Length（避免 OOM / 长时间等待）
    static constexpr size_t kMaxBodySize = 64 * 1024 * 1024; // 64 MiB

private:
    // 成员一律显式初始化，避免默认构造时出现未定义行为
    Method method_ = Method::Invalid;
    Version version_ = Version::Unknown;
    std::string path_;
    std::string query_;
    // multimap：保留同名头（例如多个 Cookie）；key 统一转小写存储
    std::multimap<std::string, std::string> headers_;
    std::string body_;

public:
    void setMethod(Method method) { method_ = method; }
    void setVersion(Version version) { version_ = version; }
    void setPath(const std::string& path) { path_ = path; }
    void setQuery(const std::string& query) { query_ = query; }

    // 用指针区间表示 field/value，避免为整行构造临时 std::string。
    // 内部会把 field 去尾空白并转小写、value 去首尾空白。
    void addHeader(const char* start, const char* colon, const char* end);

    void setBody(const std::string& body) { body_ = body; }

    Method method() const { return method_; }
    Version version() const { return version_; }
    const std::string& path() const { return path_; }
    const std::string& query() const { return query_; }
    const std::string& body() const { return body_; } // 供路由回调读取请求体

    // 取不到时返回空串而不是抛异常（HTTP 头都是可选的，缺失是常态）
    std::string header(const std::string& field) const;

    // 返回同名头的全部值，按插入顺序；取不到时返回空 vector
    std::vector<std::string> headerValues(const std::string& field) const;

    // 严格解析 Content-Length；重复、非法或超过上限时返回对应状态
    ContentLengthResult parseContentLength(size_t& length) const;

    // 兼容旧接口：非法值返回 0，超过上限返回 kMaxBodySize + 1
    size_t contentLength() const;

    bool isKeepAlive() const;

    void swap(HttpRequest& other);
    void reset();
};
