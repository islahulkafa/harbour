#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>

#include "crypto/error.hpp"

namespace harbour {

struct DiskSpaceInfo {
    std::uint64_t available_bytes{0};
    std::uint64_t total_bytes{0};
};

/// Queries available and total bytes on the volume containing `path` (walking up to the nearest
/// existing ancestor directory if `path` does not yet exist).
[[nodiscard]] std::optional<DiskSpaceInfo>
QueryDiskSpace(const std::filesystem::path& path) noexcept;

class NativeFile {
public:
    NativeFile() noexcept = default;
    ~NativeFile() noexcept;

    NativeFile(const NativeFile&) = delete;
    NativeFile& operator=(const NativeFile&) = delete;
    NativeFile(NativeFile&& other) noexcept;
    NativeFile& operator=(NativeFile&& other) noexcept;

    [[nodiscard]] static Result<NativeFile> OpenReadWrite(const std::filesystem::path& path,
                                                          bool create_parents = true);
    [[nodiscard]] static Result<NativeFile> OpenReadOnly(const std::filesystem::path& path);

    [[nodiscard]] bool IsValid() const noexcept;
    void Close() noexcept;

    [[nodiscard]] Result<void> EnableSparse();
    [[nodiscard]] Result<void> Preallocate(std::uint64_t size);
    [[nodiscard]] Result<void> SetLength(std::uint64_t size);
    [[nodiscard]] Result<std::uint64_t> Size() const;
    [[nodiscard]] Result<std::size_t> ReadAt(std::uint64_t offset, std::span<std::byte> out) const;
    [[nodiscard]] Result<std::size_t> WriteAt(std::uint64_t offset,
                                              std::span<const std::byte> data);
    [[nodiscard]] Result<void> Flush();

private:
    explicit NativeFile(void* handle) noexcept : handle_(handle) {}
    void* handle_{nullptr};
};

} // namespace harbour
