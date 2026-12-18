#pragma once

#include "FileSystem/api/FileSystemManager.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace ContentLoader
{
    // The bytes (or text) of the file at a virtual path, or nullopt, without a log: the loader reports the failure
    // once, by the virtual path. IsFile is asked first, so a missing file is not logged by the file system, and
    // nothing the read throws (an allocation, a file gone in between) leaves the DLL.
    [[nodiscard]] std::optional<std::vector<std::byte>> ReadModelFile(const FS::FileSystemManager& fileSystem,
                                                                      const std::string&           virtualPath);
    [[nodiscard]] std::optional<std::string> ReadModelText(const FS::FileSystemManager& fileSystem,
                                                           const std::string&           virtualPath);
}
