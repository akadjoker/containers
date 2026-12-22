#pragma once

// What a program needs to keep a secret of its own (the token of a local
// server): random bytes of the system, a file only the user reads, and a
// comparison whose time does not tell how much was right.

#include "span.hpp"
#include "string.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ct
{
    /* Bytes of the system's own generator. false when it gives none: there is no weaker one behind it. */
    inline bool random_bytes(void *out, std::size_t size) noexcept
    {
#if defined(_WIN32)
        using Generate = BOOLEAN(APIENTRY *)(PVOID, ULONG); // RtlGenRandom
        HMODULE library = LoadLibraryExA("advapi32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library) return false;
        Generate generate = reinterpret_cast<Generate>(reinterpret_cast<void *>(GetProcAddress(library, "SystemFunction036")));
        const bool done = generate && size <= 0xffffffffu && generate(out, static_cast<ULONG>(size));
        FreeLibrary(library);
        return done;
#else
        const int fd = ::open("/dev/urandom", O_RDONLY | O_CLOEXEC);
        if (fd < 0) return false;
        std::uint8_t *at = static_cast<std::uint8_t *>(out);
        while (size > 0)
        {
            const ssize_t count = ::read(fd, at, size);
            if (count <= 0) break;
            at += count;
            size -= static_cast<std::size_t>(count);
        }
        ::close(fd);
        return size == 0;
#endif
    }

    /* `bytes` random bytes as hexadecimal; empty when the system gives none. */
    inline String random_hex(std::size_t bytes)
    {
        String text;
        for (std::size_t i = 0; i < bytes; ++i)
        {
            std::uint8_t byte;
            if (!random_bytes(&byte, 1)) return String();
            text.push_back("0123456789abcdef"[byte >> 4]);
            text.push_back("0123456789abcdef"[byte & 15]);
        }
        return text;
    }

    /* Writes a file that only the user reads: mode 0600, also when it was there with another. On Windows the folder says who
       reads it (one under the user's profile is the user's own). */
    inline bool write_secret_file(const char *path, StringView text) noexcept
    {
#if defined(_WIN32)
        std::FILE *file = std::fopen(path, "wb");
#else
        const int fd = ::open(path, O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0600);
        if (fd < 0) return false;
        if (::fchmod(fd, 0600) != 0)
        {
            ::close(fd);
            return false;
        }
        std::FILE *file = ::fdopen(fd, "wb");
        if (!file) ::close(fd);
#endif
        if (!file) return false;
        const bool written = std::fwrite(text.data(), 1, text.size(), file) == text.size();
        return std::fclose(file) == 0 && written;
    }

    inline bool secret_equal(StringView a, StringView b) noexcept
    {
        std::size_t different = a.size() ^ b.size();
        for (std::size_t i = 0; i < a.size(); ++i)
            different |= static_cast<std::size_t>(static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b.empty() ? 0 : b[i % b.size()]));
        return different == 0;
    }
}
