#pragma once

#include <string>

namespace ContentLoader
{
    // relative next to the virtual path file, with "." and ".." segments folded (a ".." past the mount's root is
    // dropped) and backslashes as slashes.
    std::string ResolveNextTo(const std::string& file, const std::string& relative);
}
