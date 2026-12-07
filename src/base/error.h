// Errors are values. A function that can fail returns Result<T>: either the
// value or an Error with a message number and a text. Nothing is thrown
// across module boundaries for an expected failure (a missing file, a tool
// that exits non-zero), so a failure cannot be swallowed by accident: the
// caller has to look at the result to get the value out.

#ifndef RTK_BASE_ERROR_H
#define RTK_BASE_ERROR_H

#include <expected>
#include <string>
#include <utility>

#include "base/msg.h"

namespace rtk {

struct Error {
    Msg code = Msg::None;
    std::string text;
};

template <class T> using Result = std::expected<T, Error>;

inline std::unexpected<Error> fail(Msg code, std::string text) {
    return std::unexpected(Error{code, std::move(text)});
}

} // namespace rtk

#endif
