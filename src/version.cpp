// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "taildex/version.h"

namespace taildex {

// TAILDEX_VERSION is the project() version, handed over by the build so that
// CMakeLists.txt is the one place it is written.
std::string_view Version() { return TAILDEX_VERSION; }

}  // namespace taildex
