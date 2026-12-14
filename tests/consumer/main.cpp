// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include <cstdio>
#include <string>

#include <taildex/version.h>

int main() {
    const std::string version(taildex::Version());

    std::printf("%s\n", version.c_str());
    return version.empty() ? 1 : 0;
}
