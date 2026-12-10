
#include "Buffer.h"

#include <algorithm>
#include <cstring>
#include <cerrno>
#include <stdexcept>
#include <sys/uio.h>
#include <unistd.h>

Buffer::Buffer(size_t initialSize)
    : buffer_(initialSize > 0 ? initialSize : 1)
{
}


size_t Buffer::readableBytes() const
{
    return writerIndex_ - readerIndex_;
}


size_t Buffer::writableBytes() const
{
    return buffer_.size() - writerIndex_;
}


size_t Buffer::prependableBytes() const
{
    return readerIndex_;
}


bool Buffer::empty() const
{
    return readableBytes() == 0;
}


const char* Buffer::peek() const
{
    return buffer_.data() + readerIndex_;
}


char* Buffer::beginWrite()
{
    return buffer_.data() + writerIndex_;
}


const char* Buffer::beginWrite() const
{
    return buffer_.data() + writerIndex_;
}


void Buffer::retrieve(size_t len)
{
    if (len > readableBytes())
    {
        throw std::out_of_range(
            "Buffer retrieve out of range"
        );
    }

    if (len < readableBytes())
    {
        readerIndex_ += len;
    }
    else
    {
        retrieveAll();
    }
}


void Buffer::retrieveAll()
{
    readerIndex_ = 0;
    writerIndex_ = 0;
}


std::string Buffer::retrieveAsString(size_t len)
{
    if (len > readableBytes())
    {
        throw std::out_of_range(
            "Buffer retrieveAsString out of range"
        );
    }

    std::string result(peek(), len);

    retrieve(len);

    return result;
}


std::string Buffer::retrieveAllAsString()
{
    return retrieveAsString(readableBytes());
}


std::string_view Buffer::view() const
{
    return std::string_view(
        peek(),
        readableBytes()
    );
}


void Buffer::append(const char* data, size_t len)
{
    if (len == 0)
    {
        return;
    }

    // data 不得指向当前 Buffer 内部
    ensureWritableBytes(len);

    std::memcpy(
        beginWrite(),
        data,
        len
    );

    hasWritten(len);
}


void Buffer::append(std::string_view data)
{
    append(data.data(), data.size());
}


void Buffer::ensureWritableBytes(size_t len)
{
    if (writableBytes() < len)
    {
        makeSpace(len);
    }
}


void Buffer::hasWritten(size_t len)
{
    if (len > writableBytes())
    {
        throw std::out_of_range(
            "Buffer hasWritten out of range"
        );
    }

    writerIndex_ += len;
}


void Buffer::makeSpace(size_t len)
{
    if (writableBytes() +
        prependableBytes() < len)
    {
        if (len > buffer_.max_size() - writerIndex_)
        {
            throw std::length_error(
                "Buffer capacity overflow"
            );
        }

        // 空间不足，扩容
        buffer_.resize(writerIndex_ + len);
    }
    else
    {
        // 回收前面已经消费的空间
        size_t readable = readableBytes();

        std::memmove(
            buffer_.data(),
            peek(),
            readable
        );

        readerIndex_ = 0;

        writerIndex_ = readable;
    }
}


const char* Buffer::findCRLF() const
{
    static constexpr char CRLF[] = "\r\n";

    const char* result = std::search(
        peek(),
        beginWrite(),
        CRLF,
        CRLF + 2
    );

    return result == beginWrite()
        ? nullptr
        : result;
}


ssize_t Buffer::readFd(
    int fd,
    int* savedErrno,
    size_t maxBytes)
{
    if (maxBytes == 0)
    {
        if (savedErrno)
        {
            *savedErrno = EINVAL;
        }

        return -1;
    }

    char extraBuffer[65536];

    size_t writable = std::min(
        writableBytes(),
        maxBytes
    );

    size_t extraSize = std::min(
        sizeof(extraBuffer),
        maxBytes - writable
    );

    struct iovec vec[2];

    vec[0].iov_base = beginWrite();
    vec[0].iov_len = writable;

    vec[1].iov_base = extraBuffer;
    vec[1].iov_len = extraSize;

    int iovCount = extraSize > 0 ? 2 : 1;

    ssize_t n;

    do
    {
        n = ::readv(fd, vec, iovCount);
    }
    while (n < 0 && errno == EINTR);

    if (n < 0)
    {
        if (savedErrno)
        {
            *savedErrno = errno;
        }
    }
    else if (static_cast<size_t>(n) <= writable)
    {
        writerIndex_ += static_cast<size_t>(n);
    }
    else
    {
        writerIndex_ += writable;

        append(
            extraBuffer,
            static_cast<size_t>(n) - writable
        );
    }

    return n;
}


size_t Buffer::internalCapacity() const
{
    return buffer_.capacity();
}
