#include "MaterialPath.hpp"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <system_error>
#include <vector>

namespace ContentLoader
{
    std::string ResolveNextTo(const std::string& file, const std::string& relative)
    {
        const size_t      mountEnd = file.find("://");
        const size_t      rootEnd  = mountEnd == std::string::npos ? 0 : mountEnd + 3;
        const std::string mount    = file.substr(0, rootEnd);
        std::string       joined   = file.substr(rootEnd);
        const size_t      slash    = joined.find_last_of("/\\");
        joined = (slash == std::string::npos ? std::string() : joined.substr(0, slash + 1)) + relative;
        std::replace(joined.begin(), joined.end(), '\\', '/');

        std::vector<std::string> segments;
        size_t                   start = 0;
        while (start <= joined.size())
        {
            const size_t      end     = std::min(joined.find('/', start), joined.size());
            const std::string segment = joined.substr(start, end - start);
            if (segment == "..")
            {
                if (!segments.empty())
                {
                    segments.pop_back();
                }
            }
            else if (!segment.empty() && segment != ".")
            {
                segments.push_back(segment);
            }
            start = end + 1;
        }
        std::string result = mount;
        for (size_t i = 0; i < segments.size(); ++i)
        {
            result += (i ? "/" : "") + segments[i];
        }
        return result;
    }

    bool IsFile(const std::string& virtualPath, const FS::FileSystemManager& fileSystem)
    {
        try
        {
            const auto      path = fileSystem.ResolvePhysical(virtualPath);
            std::error_code error;
            return path.has_value() && std::filesystem::is_regular_file(*path, error);
        }
        catch (const std::exception&)
        {
            return false;
        }
    }
}
