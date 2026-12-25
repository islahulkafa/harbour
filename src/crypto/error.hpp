#pragma once

#include <expected>
#include <format>
#include <source_location>
#include <string>
#include <utility>

namespace harbour {

enum class ErrorCode {
    InvalidArgument,
    ParseError,
    OutOfRange,
    IoError,
    NetworkError,
    TlsError,
    ProtocolError,
    HashMismatch,
    Timeout,
    Cancelled,
    NotFound,
    PermissionDenied,
    InternalFault,
    Unsupported
};

struct Error {
    ErrorCode code{ErrorCode::InternalFault};
    std::string message;
    std::source_location location;

    Error(
        ErrorCode c,
        std::string msg,
        std::source_location loc = std::source_location::current()
    )
        : code(c), message(std::move(msg)), location(loc) {}

    [[nodiscard]] std::string ToString() const {
        return std::format(
            "[{}:{}] in '{}': error {}: {}",
            location.file_name(),
            location.line(),
            location.function_name(),
            static_cast<int>(code),
            message
        );
    }
};

template <typename T>
using Result = std::expected<T, Error>;

[[nodiscard]] inline std::unexpected<Error> MakeError(
    ErrorCode code,
    std::string message,
    std::source_location loc = std::source_location::current()
) {
    return std::unexpected<Error>(Error(code, std::move(message), loc));
}

} // namespace harbour
