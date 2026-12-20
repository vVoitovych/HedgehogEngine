#include "Package.hpp"
#include "CookPlan.hpp"

#include "FileSystem/api/PackArchive.hpp"
#include "FileSystem/api/PathUtils.hpp"

#include <algorithm>
#include <cctype>
#include <cwctype>
#include <fstream>
#include <optional>
#include <system_error>

namespace Cooker
{
    namespace
    {
        constexpr std::array<const char*, 3> FORBIDDEN_NAMES      = { "editor.exe", "cooker.exe", "dialoguewindows.dll" };
        constexpr std::array<const char*, 7> FORBIDDEN_EXTENSIONS = { ".pdb", ".ilk", ".lib", ".vert", ".frag", ".comp", ".glsl" };

        std::string Lower(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        }

        bool IsForbidden(const std::filesystem::path& file)
        {
            const std::string name      = Lower(file.filename().string());
            const std::string extension = Lower(file.extension().string());
            return std::find(FORBIDDEN_NAMES.begin(), FORBIDDEN_NAMES.end(), name) != FORBIDDEN_NAMES.end() ||
                   std::find(FORBIDDEN_EXTENSIONS.begin(), FORBIDDEN_EXTENSIONS.end(), extension) != FORBIDDEN_EXTENSIONS.end() ||
                   name.ends_with("test.exe") || name.find("imgui") != std::string::npos;
        }

        // Adds sourceDir/name, at the package root, to the plan; a missing file is an error.
        void AddRootFile(CookPlan& plan, const std::filesystem::path& sourceDir, const char* name, const char* prefix,
                         const char* what)
        {
            const std::filesystem::path source = sourceDir / name;
            std::error_code             error;
            if (!std::filesystem::is_regular_file(source, error))
            {
                plan.Errors.push_back(std::string("The ") + what + " " + source.string() + " does not exist.");
                return;
            }
            plan.Files.push_back({ std::string(prefix) + name, source, std::filesystem::path(name) });
        }
    }

    ShaderCompileResult CompileEngineShaders(const std::filesystem::path& engineRoot, const std::filesystem::path& glslc)
    {
        ShaderCompileResult         result;
        const std::filesystem::path shaders = engineRoot / "HedgehogEngine" / "HedgehogRenderer" / "assets" / "Shaders";
        std::error_code             error;
        if (!std::filesystem::is_directory(shaders, error))
            return result;
        const std::filesystem::path compiler = glslc.empty() ? engineRoot / "ThirdParty" / "glslc" / "glslc.exe" : glslc;
        if (!std::filesystem::is_regular_file(compiler, error))
        {
            result.Warnings.push_back("No glslc at " + compiler.string() + "; shaders are packaged as they were last compiled.");
            return result;
        }
        for (const std::string& source : CompileStaleShaders(shaders, compiler, result.Compiled))
            result.Errors.push_back(source + " does not compile.");
        return result;
    }

    std::vector<std::filesystem::path> FindForbiddenPackageFiles(const std::filesystem::path& outDir)
    {
        std::vector<std::filesystem::path> forbidden;
        std::error_code                    error;
        for (auto it = std::filesystem::recursive_directory_iterator(outDir, error);
             !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
        {
            if (it->is_regular_file(error) && IsForbidden(it->path()))
                forbidden.push_back(it->path());
        }
        std::sort(forbidden.begin(), forbidden.end());
        return forbidden;
    }

    std::filesystem::path PackageStagingDir(const std::filesystem::path& outDir)
    {
        std::error_code       error;
        std::filesystem::path folder = std::filesystem::absolute(outDir, error).lexically_normal();
        if (error)
        {
            return {};
        }
        if (!folder.has_filename())
        {
            folder = folder.parent_path(); // "Build/Game/" and "Build/Game/." name Build/Game
        }
        if (!folder.has_filename())
        {
            return {}; // a drive root has no folder name to put the staging folder beside
        }
        folder += ".cook";
        return folder;
    }

    namespace
    {
        // Beside the staging manifest: the hash of the staging manifest Game.hpak was last written
        // from, and the archive's size, so an interrupted pack or a replaced archive is rewritten.
        constexpr const char* ARCHIVE_STAMP_FILE_NAME = "archive.stamp";
        constexpr const char* LOGS_FOLDER_NAME        = "logs"; // where Game.exe keeps a crashed run's log

        bool IsRootFile(const CookFile& file)
        {
            return file.VirtualPath.starts_with(RUNTIME_PATH_PREFIX) ||
                   file.VirtualPath.starts_with(LICENCE_PATH_PREFIX);
        }

        void AddCounts(PackageResult& result, const CookResult& cooked)
        {
            result.Copied += cooked.Copied;
            result.Unchanged += cooked.Unchanged;
            result.Removed += cooked.Removed;
            result.TexturesCompressed += cooked.TexturesCompressed;
            result.Errors.insert(result.Errors.end(), cooked.Errors.begin(), cooked.Errors.end());
        }

        std::string ToText(const std::filesystem::path& path)
        {
            const std::u8string text = path.u8string();
            return std::string(text.begin(), text.end());
        }

        std::wstring LowerWide(std::wstring text)
        {
            std::transform(text.begin(), text.end(), text.begin(),
                           [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
            return text;
        }

        std::optional<std::string> ReadStamp(const std::filesystem::path& staging)
        {
            std::ifstream in(staging / ARCHIVE_STAMP_FILE_NAME, std::ios::binary);
            std::string   stamp;
            if (!std::getline(in, stamp))
            {
                return std::nullopt;
            }
            return stamp;
        }

        // The stamp the archive at outDir would have if it were written from staging as it is now;
        // nullopt when the staging manifest or the archive cannot be read.
        std::optional<std::string> CurrentStamp(const std::filesystem::path& staging,
                                                const std::filesystem::path& outDir)
        {
            const std::optional<std::string> manifest = HashFile(staging / MANIFEST_FILE_NAME);
            std::error_code                  error;
            const uintmax_t size = std::filesystem::file_size(outDir / FS::PACKAGE_ARCHIVE_NAME, error);
            if (!manifest || error)
            {
                return std::nullopt;
            }
            return *manifest + " " + std::to_string(size);
        }

        // The folders under root that hold something, deepest first (links are not followed).
        std::vector<std::filesystem::path> ListNonEmptyFolders(const std::filesystem::path& root)
        {
            std::vector<std::filesystem::path> folders;
            std::error_code                    error;
            for (auto it = std::filesystem::recursive_directory_iterator(root, error);
                 !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
            {
                std::error_code entry; // a failing entry is skipped, not the rest of the walk
                if (!it->is_symlink(entry) && it->is_directory(entry) &&
                    !std::filesystem::is_empty(it->path(), entry) && !entry)
                {
                    folders.push_back(it->path());
                }
            }
            std::sort(folders.begin(), folders.end(),
                      [](const auto& a, const auto& b) { return a.native().size() > b.native().size(); });
            return folders;
        }

        // Writes outDir/Game.hpak from the content plan's files in staging. False, with the reason in
        // errors, when it cannot be written.
        bool WriteArchive(const CookPlan& content, const std::filesystem::path& staging,
                          const std::filesystem::path& outDir, std::vector<std::string>& errors)
        {
            FS::PackWriter writer;
            for (const CookFile& file : content.Files)
            {
                writer.Add(file.Target.generic_string(), staging / file.Target);
            }
            for (const CompressedTextureFile& texture : content.Textures)
            {
                writer.Add(texture.Target.generic_string(), staging / texture.Target);
            }
            if (writer.Write(outDir / FS::PACKAGE_ARCHIVE_NAME))
            {
                return true;
            }
            errors.push_back(ToText(outDir / FS::PACKAGE_ARCHIVE_NAME) + " cannot be written (see the log).");
            return false;
        }

        // Files in a packed outDir other than a runtime file, a licence, the archive, the manifest and
        // what Game.exe leaves in Logs/.
        std::vector<std::filesystem::path> FindLooseFiles(const std::filesystem::path& outDir)
        {
            std::vector<std::wstring> allowed = { std::filesystem::path(FS::PACKAGE_ARCHIVE_NAME).wstring(),
                                                  std::filesystem::path(MANIFEST_FILE_NAME).wstring() };
            for (const char* name : GAME_RUNTIME_FILES)
            {
                allowed.push_back(std::filesystem::path(name).wstring());
            }
            for (const char* name : LICENCE_FILES)
            {
                allowed.push_back(std::filesystem::path(name).wstring());
            }
            for (std::wstring& name : allowed)
            {
                name = LowerWide(name);
            }
            const std::wstring logs = std::filesystem::path(LOGS_FOLDER_NAME).wstring();

            std::vector<std::filesystem::path> loose;
            std::error_code                    error;
            for (auto it = std::filesystem::recursive_directory_iterator(outDir, error);
                 !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
            {
                const std::filesystem::path relative = it->path().lexically_relative(outDir);
                const std::wstring          first    = LowerWide(relative.begin()->wstring());
                std::error_code entry; // a failing entry is skipped, not the rest of the walk
                if (it->is_directory(entry) && !relative.has_parent_path() && first == logs)
                {
                    it.disable_recursion_pending();
                    continue;
                }
                if (!it->is_regular_file(entry))
                {
                    continue;
                }
                const bool atRoot = !relative.has_parent_path();
                if (!atRoot || std::find(allowed.begin(), allowed.end(), first) == allowed.end())
                {
                    loose.push_back(it->path());
                }
            }
            std::sort(loose.begin(), loose.end());
            return loose;
        }

        // Pack: content into the staging folder and then the archive, runtime files and licences loose.
        void CookPacked(const CookPlan& plan, const std::filesystem::path& outDir, PackageResult& result)
        {
            if (!plan.Errors.empty())
            {
                result.Errors.insert(result.Errors.end(), plan.Errors.begin(), plan.Errors.end());
                return; // nothing is touched
            }
            const std::filesystem::path staging = PackageStagingDir(outDir);
            if (staging.empty())
            {
                result.Errors.push_back("A packed game cannot be written to " + ToText(outDir) +
                                        ": its staging folder goes beside it, so it must not be a drive root.");
                return;
            }

            CookPlan content;
            CookPlan root;
            for (const CookFile& file : plan.Files)
            {
                (IsRootFile(file) ? root : content).Files.push_back(file);
            }
            content.Textures = plan.Textures;

            AddCounts(result, CookPackage(content, staging));
            if (!result.Errors.empty())
            {
                return;
            }

            // The archive first: until it exists, a loose package's content stays where it is.
            std::error_code error;
            const std::optional<std::string> stamp = ReadStamp(staging);
            if (!stamp || stamp != CurrentStamp(staging, outDir))
            {
                std::filesystem::remove(staging / ARCHIVE_STAMP_FILE_NAME, error);
                std::filesystem::create_directories(outDir, error);
                result.ArchiveWritten = WriteArchive(content, staging, outDir, result.Errors);
                if (!result.ArchiveWritten)
                {
                    return;
                }
                // Without a stamp the archive is still good: the next pack only writes it again.
                if (const std::optional<std::string> written = CurrentStamp(staging, outDir))
                {
                    std::ofstream out(staging / ARCHIVE_STAMP_FILE_NAME, std::ios::binary);
                    out << *written << '\n';
                }
            }

            // Cooked over a loose package, this removes the content its manifest lists, and then the
            // folders that removing it emptied (only those).
            const std::vector<std::filesystem::path> held = ListNonEmptyFolders(outDir);
            AddCounts(result, CookPackage(root, outDir));
            for (const std::filesystem::path& folder : held)
            {
                if (std::filesystem::is_empty(folder, error) && !error)
                {
                    std::filesystem::remove(folder, error);
                }
            }
            if (!result.Errors.empty())
            {
                return;
            }
            for (const std::filesystem::path& file : FindLooseFiles(outDir))
            {
                result.Errors.push_back("A packed package must not contain " + ToText(file) + ".");
            }
        }
    }

    PackageResult PackageGame(const PackageDesc& desc)
    {
        PackageResult result;

        const ShaderCompileResult shaders = CompileEngineShaders(desc.EngineRoot, desc.Glslc);
        result.ShadersCompiled            = shaders.Compiled;
        result.Warnings                   = shaders.Warnings;
        result.Errors                     = shaders.Errors;
        if (!result.Errors.empty())
            return result;

        // The project's closure, then what Game.exe needs beside it.
        std::vector<std::string> scenes = desc.ExtraScenes;
        if (desc.AllScenes)
            for (const std::string& scene : ListProjectScenes(desc.ProjectRoot))
                if (std::find(scenes.begin(), scenes.end(), scene) == scenes.end())
                    scenes.push_back(scene);
        CookPlan plan = BuildCookPlan(desc.ProjectRoot, scenes, desc.EngineRoot, desc.CompressTextures);
        for (const char* file : GAME_RUNTIME_FILES)
            AddRootFile(plan, desc.BinariesDir, file, RUNTIME_PATH_PREFIX, "runtime file");
        for (const char* file : LICENCE_FILES)
            AddRootFile(plan, desc.EngineRoot, file, LICENCE_PATH_PREFIX, "licence file");

        result.Files = plan.Files.size();
        if (desc.Pack)
        {
            CookPacked(plan, desc.OutDir, result);
        }
        else
        {
            AddCounts(result, CookPackage(plan, desc.OutDir));
            // An earlier packed package's archive would win over the loose files Game.exe now has. Only
            // once they are all there: a failed cook leaves a working packed package as it was.
            std::error_code error;
            if (result.Errors.empty())
            {
                const std::filesystem::path archive = desc.OutDir / FS::PACKAGE_ARCHIVE_NAME;
                if (std::filesystem::remove(archive, error))
                {
                    ++result.Removed;
                }
                else if (error)
                {
                    result.Errors.push_back(ToText(archive) + " cannot be removed (is the game running?): it would be "
                                            "played in place of the loose files.");
                }
            }
        }
        if (!result.Errors.empty())
            return result;

        for (const std::filesystem::path& file : FindForbiddenPackageFiles(desc.OutDir))
            result.Errors.push_back("The package must not contain " + file.string() + ".");
        return result;
    }
}
