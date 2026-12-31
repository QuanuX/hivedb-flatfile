// Copyright (c) 2026 QuanuX
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <array>
#include <filesystem>
#include <stdexcept>
#include <streambuf>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {
namespace fs = std::filesystem;

#ifndef _WIN32
class Descriptor {
  int fd = -1;

public:
  Descriptor() = default;
  Descriptor(const Descriptor &) = delete;
  Descriptor &operator=(const Descriptor &) = delete;
  ~Descriptor() {
    if (fd >= 0)
      ::close(fd);
  }
  int get() const noexcept { return fd; }
  void reset(int next) {
    if (next < 0)
      throw std::runtime_error("cannot open input file");
    if (fd >= 0)
      ::close(fd);
    fd = next;
  }
};
#endif

// A local CLI caller selects a file, absolute or relative. Bind the open file
// once and feed that same handle to the bounded parser, even across a rename.
class RegularInput final : public std::streambuf {
  std::array<char, 16384> buffer;
#ifdef _WIN32
  HANDLE file = INVALID_HANDLE_VALUE;
#else
  Descriptor file;
#endif

public:
  RegularInput(const RegularInput &) = delete;
  RegularInput &operator=(const RegularInput &) = delete;

  explicit RegularInput(const fs::path &source) {
    if (!source.has_filename() || source.filename() == ".")
      throw std::invalid_argument("expected a regular input file");
    for (const auto &part : source.relative_path()) {
      if (part == "..")
        throw std::invalid_argument("parent traversal in input path");
    }
    const auto path = source.lexically_normal();
#ifdef _WIN32
    // Reject device namespaces, alternate streams and reparse points.
    const auto drive = path.root_name().native();
    if ((!drive.empty() && (drive.size() != 2 || drive[1] != L':')) ||
        path.relative_path().native().find(L':') != std::wstring::npos)
      throw std::invalid_argument("expected a local input file");
    file = ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                         OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT |
                                            FILE_FLAG_SEQUENTIAL_SCAN,
                         nullptr);
    if (file == INVALID_HANDLE_VALUE)
      throw std::runtime_error("cannot open input file");
    BY_HANDLE_FILE_INFORMATION info{};
    if (::GetFileType(file) != FILE_TYPE_DISK ||
        !::GetFileInformationByHandle(file, &info) ||
        (info.dwFileAttributes &
         (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
      ::CloseHandle(file);
      throw std::invalid_argument("expected a regular input file");
    }
#else
    // Resolve each parent relative to the preceding directory, never by
    // reopening a previously checked pathname. No component may be a symlink.
    constexpr int directory = O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW |
#ifdef O_PATH
                              O_PATH;
#else
                              O_RDONLY;
#endif
    Descriptor parent;
    const auto parents = path.parent_path().relative_path();
#ifdef __APPLE__
    // On macOS /tmp and /var are standard aliases into /private.
    if (path.is_absolute() && !parents.empty() &&
        (*parents.begin() == "tmp" || *parents.begin() == "var"))
      parent.reset(::open("/private", directory));
    else
#endif
      parent.reset(::open(path.is_absolute() ? "/" : ".", directory));
    for (const auto &part : parents)
      parent.reset(::openat(parent.get(), part.c_str(), directory));

    const auto leaf = path.filename();
    struct stat before{}, opened{};
    if (::fstatat(parent.get(), leaf.c_str(), &before, AT_SYMLINK_NOFOLLOW) < 0 ||
        !S_ISREG(before.st_mode))
      throw std::invalid_argument("expected a regular input file");
    // A FIFO substituted between the two calls must never block the reader.
    file.reset(::openat(parent.get(), leaf.c_str(),
                        O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY));
    if (::fstat(file.get(), &opened) < 0 || !S_ISREG(opened.st_mode) ||
        before.st_dev != opened.st_dev || before.st_ino != opened.st_ino)
      throw std::runtime_error("input file changed during open");
#endif
  }

#ifdef _WIN32
  ~RegularInput() override { ::CloseHandle(file); }
#endif

protected:
  int_type underflow() override {
#ifdef _WIN32
    DWORD count = 0;
    if (!::ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()),
                    &count, nullptr))
      throw std::runtime_error("input read failed");
#else
    ssize_t count;
    do {
      count = ::read(file.get(), buffer.data(), buffer.size());
    } while (count < 0 && errno == EINTR);
    if (count < 0)
      throw std::runtime_error("input read failed");
#endif
    if (!count)
      return traits_type::eof();
    setg(buffer.data(), buffer.data(), buffer.data() + count);
    return traits_type::to_int_type(*gptr());
  }
};
} // namespace
