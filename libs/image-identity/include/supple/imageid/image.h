// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Which executable image a file is and its build id, spelled as in a crash report
// (docs/specs/diagnostics.md), so that a plug-in's file can be compared with one.
//
// Every file is hostile input. All reads go through `Source`, which refuses a range outside the
// file; every count, length and offset taken from a header is checked against the file's size
// and a constant before it is used to allocate or to read. Only headers are read.
#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace supple::imageid {

// Read-only random access to bytes: `read` fills exactly `bytes` bytes, or fails without
// touching `out`.
class Source {
  public:
    virtual ~Source() = default;
    virtual std::uint64_t size() const = 0;
    virtual bool read(std::uint64_t offset, void* out, std::size_t bytes) const = 0;
};

class MemorySource final : public Source {
  public:
    explicit MemorySource(const std::vector<std::uint8_t>& bytes) : bytes_(bytes) {}
    std::uint64_t size() const override { return bytes_.size(); }
    bool read(std::uint64_t offset, void* out, std::size_t bytes) const override;

  private:
    const std::vector<std::uint8_t>& bytes_;
};

class FileSource final : public Source {
  public:
    explicit FileSource(const std::filesystem::path& path);
    bool ok() const { return ok_; }
    std::uint64_t size() const override { return size_; }
    bool read(std::uint64_t offset, void* out, std::size_t bytes) const override;

  private:
    mutable std::ifstream file_;
    std::uint64_t size_ = 0;
    bool ok_ = false;
};

enum class Format { Elf, MachO, Pe };
struct Image {
    Format format = Format::Elf;
    std::string id;  // lowercase hex; empty when the image has none
};

// The images in `source`: one, or each architecture of a universal Mach-O file. Empty when it is
// not a supported image (64-bit little-endian ELF, 64-bit Mach-O or PE32+).
std::vector<Image> identify(const Source& source);

}  // namespace supple::imageid
