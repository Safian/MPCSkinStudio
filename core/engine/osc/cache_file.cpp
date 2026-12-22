// SynthyBoy - engine: the file operations of the wavetable disk cache (POSIX: descriptors, rename, utimensat).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "cache_file.h"

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace synthyboy
{
namespace synth
{
namespace cachefile
{
namespace
{
bool writeExact (int fd, const uint8_t* src, size_t size) noexcept
{
    size_t done = 0;
    while (done < size)
    {
        const ssize_t w = ::write (fd, src + done, size - done);
        if (w > 0)
            done += static_cast<size_t> (w);
        else if (w < 0 && errno == EINTR)
            continue;
        else
            return false;
    }
    return true;
}
} // namespace

Reader::Open Reader::open (const std::string& path, uint64_t minBytes, uint64_t maxBytes) noexcept
{
    close();
    const int fd = ::open (path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return errno == ENOENT ? Open::missing : Open::refused;
    struct stat st {};
    if (::fstat (fd, &st) != 0 || ! S_ISREG (st.st_mode) || st.st_size < 0 || static_cast<uint64_t> (st.st_size) < minBytes || static_cast<uint64_t> (st.st_size) > maxBytes)
    {
        ::close (fd);
        return Open::refused;
    }
    fd_ = fd;
    size_ = static_cast<uint64_t> (st.st_size);
    return Open::ok;
}

bool Reader::readExact (uint8_t* dst, size_t size) noexcept
{
    if (fd_ < 0)
        return false;
    size_t got = 0;
    while (got < size)
    {
        const ssize_t n = ::read (fd_, dst + got, size - got);
        if (n > 0)
            got += static_cast<size_t> (n);
        else if (n < 0 && errno == EINTR)
            continue;
        else
            return false;
    }
    return true;
}

void Reader::close() noexcept
{
    if (fd_ >= 0)
        ::close (fd_);
    fd_ = -1;
    size_ = 0;
}

bool readWhole (const std::string& path, uint64_t minBytes, uint64_t maxBytes, std::vector<uint8_t>& out) noexcept
{
    out.clear();
    Reader reader;
    if (reader.open (path, minBytes, maxBytes) != Reader::Open::ok)
        return false;
    try { out.resize (static_cast<size_t> (reader.size())); }
    catch (...) { return false; }
    if (! reader.readExact (out.data(), out.size()))
    {
        out.clear();
        return false;
    }
    return true;
}

bool writeAtomic (const std::string& path, const uint8_t* p0, size_t s0, const uint8_t* p1, size_t s1, const uint8_t* p2, size_t s2, const uint8_t* p3, size_t s3) noexcept
{
    static std::atomic<uint64_t> seq { 0 };
    const uint64_t id = seq.fetch_add (1u, std::memory_order_relaxed);
    char tmp[1024];
    const int n = std::snprintf (tmp, sizeof tmp, "%s.tmp.%ld.%llu", path.c_str(), static_cast<long> (::getpid()), static_cast<unsigned long long> (id));
    if (n <= 0 || static_cast<size_t> (n) >= sizeof tmp)
        return false;
    ::unlink (tmp);
    const int fd = ::open (tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd < 0)
        return false;
    bool ok = (s0 == 0u || writeExact (fd, p0, s0)) && (s1 == 0u || writeExact (fd, p1, s1)) && (s2 == 0u || writeExact (fd, p2, s2)) && (s3 == 0u || writeExact (fd, p3, s3));
    if (::close (fd) != 0)
        ok = false;
    if (! ok || ::rename (tmp, path.c_str()) != 0)
    {
        ::unlink (tmp);
        return false;
    }
    return true;
}

void touch (const std::string& path) noexcept
{
    ::utimensat (AT_FDCWD, path.c_str(), nullptr, AT_SYMLINK_NOFOLLOW);
}
} // namespace cachefile
} // namespace synth
} // namespace synthyboy
