#include "platform/file.hpp"

#include <format>
#include <limits>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#include <winioctl.h>
#endif

namespace harbour {

namespace {

#ifdef _WIN32
[[nodiscard]] HANDLE ToWinHandle(void* ptr) noexcept {
    return ptr == nullptr ? INVALID_HANDLE_VALUE : static_cast<HANDLE>(ptr);
}

[[nodiscard]] std::string FormatWin32IoError(std::string_view op, DWORD err) {
    if (err == ERROR_DISK_FULL || err == ERROR_HANDLE_DISK_FULL) {
        return std::format("Disk full ({} failed, Win32 {})", op, err);
    }
    return std::format("{} failed (Win32 {})", op, err);
}
#endif

} // namespace

std::optional<DiskSpaceInfo> QueryDiskSpace(const std::filesystem::path& path) noexcept {
#ifdef _WIN32
    std::error_code ec;
    std::filesystem::path probe = path;
    if (probe.empty()) {
        probe = std::filesystem::current_path(ec);
    } else if (probe.is_relative()) {
        const auto abs = std::filesystem::absolute(probe, ec);
        if (!ec && !abs.empty()) {
            probe = abs;
        }
    }
    while (!probe.empty() && !std::filesystem::exists(probe, ec)) {
        const auto parent = probe.parent_path();
        if (parent == probe) {
            break;
        }
        probe = parent;
    }
    if (probe.empty()) {
        return std::nullopt;
    }
    if (!std::filesystem::is_directory(probe, ec) && probe.has_parent_path()) {
        probe = probe.parent_path();
    }
    ULARGE_INTEGER avail{};
    ULARGE_INTEGER total{};
    if (GetDiskFreeSpaceExW(probe.c_str(), &avail, &total, nullptr) == FALSE) {
        return std::nullopt;
    }
    return DiskSpaceInfo{avail.QuadPart, total.QuadPart};
#else
    (void)path;
    return std::nullopt;
#endif
}

NativeFile::~NativeFile() noexcept { Close(); }

NativeFile::NativeFile(NativeFile&& other) noexcept
    : handle_(std::exchange(other.handle_, nullptr)) {}

NativeFile& NativeFile::operator=(NativeFile&& other) noexcept {
    if (this != &other) {
        Close();
        handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
}

bool NativeFile::IsValid() const noexcept { return handle_ != nullptr; }

void NativeFile::Close() noexcept {
    if (handle_ != nullptr) {
        CloseHandle(ToWinHandle(handle_));
        handle_ = nullptr;
    }
}

Result<NativeFile> NativeFile::OpenReadWrite(const std::filesystem::path& path,
                                             bool create_parents) {
    if (create_parents && path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            return MakeError(ErrorCode::IoError,
                             std::format("Failed to create parent directories: {}", ec.message()));
        }
    }

    const std::wstring wpath = path.wstring();
    const HANDLE h =
        CreateFileW(wpath.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return MakeError(ErrorCode::IoError,
                         std::format("CreateFileW(RW) failed (Win32 {})", GetLastError()));
    }
    return NativeFile(h);
}

Result<NativeFile> NativeFile::OpenReadOnly(const std::filesystem::path& path) {
    const std::wstring wpath = path.wstring();
    const HANDLE h =
        CreateFileW(wpath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return MakeError(ErrorCode::NotFound,
                         std::format("CreateFileW(RO) failed (Win32 {})", GetLastError()));
    }
    return NativeFile(h);
}

Result<void> NativeFile::EnableSparse() {
    DWORD bytes_returned = 0;
    if (DeviceIoControl(ToWinHandle(handle_), FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0,
                        &bytes_returned, nullptr) == FALSE) {
        // Non-NTFS filesystems (e.g. FAT32/exFAT) may reject FSCTL_SET_SPARSE; treat as non-fatal
        const DWORD err = GetLastError();
        if (err != ERROR_INVALID_FUNCTION && err != ERROR_NOT_SUPPORTED) {
            return MakeError(ErrorCode::IoError,
                             std::format("FSCTL_SET_SPARSE failed (Win32 {})", err));
        }
    }
    return {};
}

Result<void> NativeFile::Preallocate(std::uint64_t size) {
    if (size == 0U) {
        return SetLength(0U);
    }
    FILE_ALLOCATION_INFO alloc{};
    alloc.AllocationSize.QuadPart = static_cast<LONGLONG>(size);
    if (SetFileInformationByHandle(ToWinHandle(handle_), FileAllocationInfo, &alloc,
                                   sizeof(alloc)) == FALSE) {
        const DWORD err = GetLastError();
        if (err != ERROR_INVALID_FUNCTION && err != ERROR_NOT_SUPPORTED &&
            err != ERROR_INVALID_PARAMETER) {
            return MakeError(
                ErrorCode::IoError,
                FormatWin32IoError("SetFileInformationByHandle(FileAllocationInfo)", err));
        }
    }
    return SetLength(size);
}

Result<void> NativeFile::SetLength(std::uint64_t size) {
    LARGE_INTEGER li{};
    li.QuadPart = static_cast<LONGLONG>(size);
    if (SetFilePointerEx(ToWinHandle(handle_), li, nullptr, FILE_BEGIN) == FALSE) {
        return MakeError(ErrorCode::IoError,
                         std::format("SetFilePointerEx failed (Win32 {})", GetLastError()));
    }
    if (SetEndOfFile(ToWinHandle(handle_)) == FALSE) {
        return MakeError(ErrorCode::IoError, FormatWin32IoError("SetEndOfFile", GetLastError()));
    }
    return {};
}

Result<std::uint64_t> NativeFile::Size() const {
    LARGE_INTEGER li{};
    if (GetFileSizeEx(ToWinHandle(handle_), &li) == FALSE) {
        return MakeError(ErrorCode::IoError,
                         std::format("GetFileSizeEx failed (Win32 {})", GetLastError()));
    }
    return static_cast<std::uint64_t>(li.QuadPart);
}

Result<std::size_t> NativeFile::ReadAt(std::uint64_t offset, std::span<std::byte> out) const {
    if (out.empty()) {
        return std::size_t{0};
    }
    if (out.size() > std::numeric_limits<DWORD>::max()) {
        return MakeError(ErrorCode::OutOfRange, "ReadAt size exceeds DWORD limit");
    }

    OVERLAPPED ov{};
    ov.Offset = static_cast<DWORD>(offset & 0xFFFFFFFFULL);
    ov.OffsetHigh = static_cast<DWORD>(offset >> 32ULL);

    DWORD bytes_read = 0;
    if (ReadFile(ToWinHandle(handle_), out.data(), static_cast<DWORD>(out.size()), &bytes_read,
                 &ov) == FALSE) {
        const DWORD err = GetLastError();
        if (err == ERROR_HANDLE_EOF) {
            return static_cast<std::size_t>(bytes_read);
        }
        return MakeError(ErrorCode::IoError, std::format("ReadFile failed (Win32 {})", err));
    }
    return static_cast<std::size_t>(bytes_read);
}

Result<std::size_t> NativeFile::WriteAt(std::uint64_t offset, std::span<const std::byte> data) {
    if (data.empty()) {
        return std::size_t{0};
    }
    if (data.size() > std::numeric_limits<DWORD>::max()) {
        return MakeError(ErrorCode::OutOfRange, "WriteAt size exceeds DWORD limit");
    }

    OVERLAPPED ov{};
    ov.Offset = static_cast<DWORD>(offset & 0xFFFFFFFFULL);
    ov.OffsetHigh = static_cast<DWORD>(offset >> 32ULL);

    DWORD bytes_written = 0;
    if (WriteFile(ToWinHandle(handle_), data.data(), static_cast<DWORD>(data.size()),
                  &bytes_written, &ov) == FALSE) {
        return MakeError(ErrorCode::IoError, FormatWin32IoError("WriteFile", GetLastError()));
    }
    return static_cast<std::size_t>(bytes_written);
}

Result<void> NativeFile::Flush() {
    if (FlushFileBuffers(ToWinHandle(handle_)) == FALSE) {
        return MakeError(ErrorCode::IoError,
                         std::format("FlushFileBuffers failed (Win32 {})", GetLastError()));
    }
    return {};
}

} // namespace harbour
