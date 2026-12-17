#pragma once

#include "FileSystem/api/FileSystemManager.hpp"

#include <string>

namespace ContentLoader
{
    // relative next to the virtual path file, with "." and ".." segments folded (a ".." past the mount's root is
    // dropped) and backslashes as slashes.
    std::string ResolveNextTo(const std::string& file, const std::string& relative);

    // Not FileSystemManager::Exists, which takes a folder too and throws for a name too long to be a file's.
    // Resolving a path throws when it is not text of the system's code page, as one in a double-byte code page is
    // once a byte of a letter was taken for a slash.
    [[nodiscard]] bool IsFile(const std::string& virtualPath, const FS::FileSystemManager& fileSystem);
}
