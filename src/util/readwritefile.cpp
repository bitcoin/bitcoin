// Copyright (c) 2015-present The Bitcoin Core developers
// Copyright (c) 2017 The Zcash developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <util/readwritefile.h>

#include <streams.h>
#include <tinyformat.h>
#include <util/fs.h>
#include <util/syserror.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <string>
#include <sys/stat.h>
#include <utility>

#ifdef WIN32
#include <io.h>
#include <sys/types.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

std::pair<bool,std::string> ReadBinaryFile(const fs::path &filename, size_t maxsize)
{
    FILE *f = fsbridge::fopen(filename, "rb");
    if (f == nullptr)
        return std::make_pair(false,"");
    std::string retval;
    char buffer[128];
    do {
        const size_t n = fread(buffer, 1, std::min(sizeof(buffer), maxsize - retval.size()), f);
        // Check for reading errors so we don't return any data if we couldn't
        // read the entire file (or up to maxsize)
        if (ferror(f)) {
            fclose(f);
            return std::make_pair(false,"");
        }
        retval.append(buffer, buffer+n);
    } while (!feof(f) && retval.size() < maxsize);
    fclose(f);
    return std::make_pair(true,retval);
}

bool WriteBinaryFile(const fs::path &filename, const std::string &data)
{
    FILE *f = fsbridge::fopen(filename, "wb");
    if (f == nullptr)
        return false;
    if (fwrite(data.data(), 1, data.size(), f) != data.size()) {
        fclose(f);
        return false;
    }
    if (fclose(f) != 0) {
        return false;
    }
    return true;
}

util::Expected<std::vector<uint8_t>, std::string> ReadMaliciousFile(const fs::path& path, size_t must_size)
{
    const auto io_error{[](const char* operation, int err = errno) {
        return util::Unexpected{strprintf("%s: %s", operation, SysErrorString(err))};
    }};

#ifdef WIN32
    FILE* file{fsbridge::fopen(path, "rb")};
    if (file == nullptr) {
        return io_error("fopen");
    }
#else
    // O_NONBLOCK so open() does not hang on a FIFO (or a symlink to one). It has
    // no effect on reads from regular files.
    const int fd{open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC)};
    if (fd < 0) {
        return io_error("open");
    }
    FILE* file{fdopen(fd, "rb")};
    if (file == nullptr) {
        const int err{errno};
        close(fd);
        return io_error("fdopen", err);
    }
#endif

    AutoFile auto_closer{file};

#ifdef WIN32
    struct _stat64 st;
    if (_fstat64(_fileno(file), &st) != 0) {
        return io_error("fstat");
    }
    const bool is_regular{(st.st_mode & _S_IFMT) == _S_IFREG};
#else
    struct stat st;
    if (fstat(fd, &st) != 0) {
        return io_error("fstat");
    }
    const bool is_regular{S_ISREG(st.st_mode)};
#endif

    if (!is_regular) {
        return util::Unexpected{"not a regular file"};
    }
    if (std::cmp_not_equal(st.st_size, must_size)) {
        return util::Unexpected{strprintf("file size is %d bytes, expected %d bytes", st.st_size, must_size)};
    }

    std::vector<uint8_t> data(must_size);
    const size_t got{std::fread(data.data(), 1, must_size, file)};
    if (got != must_size) {
        if (std::ferror(file)) {
            return io_error("read");
        }
        // File was truncated after fstat().
        return util::Unexpected{strprintf("unexpected end of file after %d bytes", got)};
    }

    return data;
}
