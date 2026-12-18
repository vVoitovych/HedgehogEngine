#include "ModelFile.hpp"

#include <exception>

namespace ContentLoader
{
    std::optional<std::vector<std::byte>> ReadModelFile(const FS::FileSystemManager& fileSystem,
                                                        const std::string&           virtualPath)
    {
        try
        {
            return fileSystem.IsFile(virtualPath) ? fileSystem.ReadFile(virtualPath) : std::nullopt;
        }
        catch (const std::exception&)
        {
            return std::nullopt;
        }
    }

    std::optional<std::string> ReadModelText(const FS::FileSystemManager& fileSystem, const std::string& virtualPath)
    {
        try
        {
            return fileSystem.IsFile(virtualPath) ? fileSystem.ReadTextFile(virtualPath) : std::nullopt;
        }
        catch (const std::exception&)
        {
            return std::nullopt;
        }
    }
}
