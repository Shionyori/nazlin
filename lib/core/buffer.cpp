#include "core/buffer.h"

#include <algorithm>
#include <cerrno>
#include <sys/uio.h>
#include <unistd.h>

Buffer::Buffer(size_t initSize) : buffer(initSize), readIndex(0), writeIndex(0) {}

Buffer::~Buffer() {}

Buffer::Buffer(Buffer&& other) : buffer(std::move(other.buffer)), readIndex(other.readIndex), writeIndex(other.writeIndex) {
    other.readIndex = 0;
    other.writeIndex = 0;
}

Buffer& Buffer::operator=(Buffer&& other) {
    if (this != &other) {
        buffer = std::move(other.buffer);
        readIndex = other.readIndex;
        writeIndex = other.writeIndex;

        other.readIndex = 0;
        other.writeIndex = 0;
    }
    return *this;
}

ssize_t Buffer::readFd(int fd, int* savedErrno)
{
    char temp_buffer[50000];
    struct iovec vec[2];
    const size_t writable = writableBytes();

    // 旧版本：&*buffer.begin() 解引用迭代器 -> char& -> &取地址 -> char*
    vec[0].iov_base = buffer.data() + writeIndex;
    vec[0].iov_len = writable;
    vec[1].iov_base = temp_buffer;
    vec[1].iov_len = sizeof(temp_buffer);

    // 读取数据（如果 buffer 空间不足则剩余数据读入 temp_buffer）
    ssize_t n;
    do
    {
        n = ::readv(fd, vec, 2);
    } while (n < 0 && errno == EINTR); // 如果被信号中断，继续读取

    if(n < 0)
    {
        if(savedErrno) *savedErrno = errno;
        return -1;
    }

    if(static_cast<size_t>(n) <= writable)
    {
        writeIndex += n;
    }
    else
    {
        writeIndex = buffer.size();
        append(temp_buffer, static_cast<size_t>(n) - writable); // 将 temp_buffer 的数据追加到 buffer
    }
    return n;
}

// 若对端已关闭连接，继续写会触发 SIGPIPE 信号（默认终止进程）
// 为了保持 Buffer 与 socket 解耦，这里不做优化
// 建议在更上层使用 Socket::send() 重新实现相关逻辑，加上 MSG_NOSIGNAL 以禁用 SIGPIPE 信号
ssize_t Buffer::writeFd(int fd, int* savedErrno)
{
    ssize_t n;
    do
    {
        n = ::write(fd, peek(), readableBytes());
    } while (n < 0 && errno == EINTR); // 如果被信号中断，继续写入
    if(n < 0)
    {
        if(savedErrno) *savedErrno = errno;
        return -1;
    }
    retrieve(n);
    return n;
}

void Buffer::append(const char* data, size_t len)
{
    if(len > writableBytes())
    {
        makeSpace(len);
    }
    std::copy(data, data + len, buffer.data() + writeIndex);
    writeIndex += len;
}

void Buffer::append(const std::string& data) {
    append(data.c_str(), data.size());
}

void Buffer::append(const Buffer& data) {
    append(data.peek(), data.readableBytes());
}

void Buffer::retrieve(size_t len) 
{
    if(len >= readableBytes()) retrieveAll();
    else 
    {
        readIndex += len;
    }
}

void Buffer::retrieveAll()
{
    readIndex = 0;
    writeIndex = 0;
}

void Buffer::makeSpace(size_t len)
{
    if (writableBytes() + prependBytes() < len)
    {
        buffer.resize(writeIndex + len);
    }
    else
    {
        const size_t readable = readableBytes();
        std::copy(buffer.data() + readIndex, buffer.data() + writeIndex, buffer.data());
        readIndex = 0;
        writeIndex = readable;
    }
}

const char* Buffer::findCRLF(const char* start) const {
    const char* crlf = std::search(start, buffer.data() + writeIndex, "\r\n", "\r\n" + 2);
    return crlf == buffer.data() + writeIndex ? nullptr : crlf;
}

const char* Buffer::findCRLF() const {
    return findCRLF(peek());
}

void Buffer::retrieveUntil(const char* end) {
    size_t len = end - peek();
    retrieve(len);
}

std::string Buffer::retrieveAsString(size_t len) {
    std::string result(peek(), len);
    retrieve(len);
    return result;
}