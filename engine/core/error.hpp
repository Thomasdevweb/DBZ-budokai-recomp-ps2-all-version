// Error types shared by all engine modules.
#pragma once

#include <stdexcept>
#include <string>

namespace ps2 {

// Raised when input data (ISO, ELF, archive...) is malformed or violates a
// safety limit. Parsers must throw this instead of reading out of bounds.
class FormatError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Raised for host I/O failures (file missing, short read, write failure).
class IoError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

} // namespace ps2
