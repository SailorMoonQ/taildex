// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// version.h - which taildex this is.
//
#include <string_view>

namespace taildex {

// "MAJOR.MINOR.PATCH", the version of the library that was linked in, which
// is not necessarily the one whose headers the caller compiled against.
[[nodiscard]] std::string_view Version();

}  // namespace taildex
