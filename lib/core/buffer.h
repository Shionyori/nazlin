#pragma once

#include <cstddef>
#include <sys/types.h>
#include <vector>
#include <string>

class Buffer {
private:
    std::vector<char> buffer;
    size_t readIndex;
    size_t writeIndex;

public:
    Buffer(size_t initSize = 1024);
    ~Buffer();

    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    Buffer(Buffer&& other);
    Buffer& operator=(Buffer&& other);

    ssize_t readFd(int fd, int* savedErrno);
    ssize_t writeFd(int fd, int* savedErrno);

    void append(const char* data, size_t len);
    void append(const std::string& data);
    void append(const Buffer& data);

    const char* peek() const { return buffer.data() + readIndex; } // 返回可读数据的起始位置
    
    void retrieve(size_t len);
    void retrieveAll();

    size_t readableBytes() const { return writeIndex - readIndex; } // 可读数据的长度
    size_t writableBytes() const { return buffer.size() - writeIndex; } // 剩余可写空间的长度
    size_t prependBytes() const { return readIndex; } // 可回收的空间长度（即已读数据的长度）

    const char* findCRLF(const char* start) const; // 查找 CRLF 的位置（回车+换行，\r\n，它是 HTTP 请求/响应头的分隔标记）
    const char* findCRLF() const;
    
    void retrieveUntil(const char* end); // 取出数据直到 end 指针所指的位置
    std::string retrieveAsString(size_t len); // 取出长度为 len 的数据并返回为字符串

private:
    void makeSpace(size_t len);
};