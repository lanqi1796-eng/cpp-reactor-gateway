
#pragma once

#include <vector>
#include <string>
#include <string_view>
#include <cstddef>
#include <sys/types.h>

class Buffer
{
public:
    explicit Buffer(size_t initialSize = 4096);

    // 可读取、可写入及可回收的字节数
    size_t readableBytes() const;
    size_t writableBytes() const;
    size_t prependableBytes() const;

    bool empty() const;

    // 返回读写位置
    const char* peek() const;
    char* beginWrite();
    const char* beginWrite() const;

    // 消费数据
    void retrieve(size_t len);
    void retrieveAll();

    std::string retrieveAsString(size_t len);
    std::string retrieveAllAsString();

    // 查看数据，不转移所有权
    std::string_view view() const;

    // 写入数据
    void append(const char* data, size_t len);
    void append(std::string_view data);

    void ensureWritableBytes(size_t len);
    void hasWritten(size_t len);

    // 查找 HTTP 报文中的 CRLF
    const char* findCRLF() const;

    // 通过 readv 从 socket 读取数据
    ssize_t readFd(
        int fd,
        int* savedErrno,
        size_t maxBytes = 65536
    );

    size_t internalCapacity() const;

private:
    void makeSpace(size_t len);

private:
    std::vector<char> buffer_;

    size_t readerIndex_ = 0;
    size_t writerIndex_ = 0;
};
