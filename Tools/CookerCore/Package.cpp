#include "Package.hpp"
#include "CookPlan.hpp"

#include "FileSystem/api/PackArchive.hpp"
#include "FileSystem/api/PathUtils.hpp"

#include <algorithm>
#include <cctype>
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
        std::filesystem::path folder = outDir;
        while (!folder.empty() && !folder.has_filename())
            folder = folder.parent_path(); // "Build/Game/" names Build/Game
        folder += ".cook";
        return folder;
    }

    namespace
    {
        bool IsRootFile(const CookFile& file)
        {
            return file.VirtualPath.starts_with(RUNTIME_PATH_PREFIX) || file.VirtualPath.starts_with(LICENCE_PATH_PREFIX);
        }

        void AddCounts(PackageResult& result, const CookResult& cooked)
        {
            result.Copied             += cooked.Copied;
            result.Unchanged          += cooked.Unchanged;
            result.Removed            += cooked.Removed;
            result.TexturesCompressed += cooked.TexturesCompressed;
            result.Errors.insert(result.Errors.end(), cooked.Errors.begin(), cooked.Errors.end());
        }

        // Removes every empty folder under root (bottom up): what removing an earlier loose package's
        // files leaves behind. Folders holding anything are left alone.
        void RemoveEmptyFolders(const std::filesystem::path& root)
        {
            std::vector<std::filesystem::path> folders;
            std::error_code                    error;
            for (auto it = std::filesystem::recursive_directory_iterator(root, error);
                 !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
            {
                if (it->is_directory(error))
                    folders.push_back(it->path());
            }
            std::sort(folders.begin(), folders.end(), [](const auto& a, const auto& b) { return a.native().size() > b.native().size(); });
            for (const std::filesystem::path& folder : folders)
                if (std::filesystem::is_empty(folder, error))
                    std::filesystem::remove(folder, error);
        }

        // Writes outDir/Game.hpak from the content plan's files in staging. False, with the reason in
        // errors, when it cannot be written.
        bool WriteArchive(const CookPlan& content, const std::filesystem::path& staging, const std::filesystem::path& outDir,
                          std::vector<std::string>& errors)
        {
            FS::PackWriter writer;
            for (const CookFile& file : content.Files)
                writer.Add(file.Target.generic_string(), staging / file.Target);
            for (const CompressedTextureFile& texture : content.Textures)
                writer.Add(texture.Target.generic_string(), staging / texture.Target);
            if (writer.Write(outDir / FS::PACKAGE_ARCHIVE_NAME))
                return true;
            errors.push_back((outDir / FS::PACKAGE_ARCHIVE_NAME).string() + " cannot be written (see the log).");
            return false;
        }

        // Files in a packed outDir that are neither a runtime file, a licence, the archive nor the manifest.
        std::vector<std::filesystem::path> FindLooseFiles(const std::filesystem::path& outDir)
        {
            std::vector<std::string> allowed = { FS::PACKAGE_ARCHIVE_NAME, MANIFEST_FILE_NAME };
            allowed.insert(allowed.end(), GAME_RUNTIME_FILES.begin(), GAME_RUNTIME_FILES.end());
            allowed.insert(allowed.end(), LICENCE_FILES.begin(), LICENCE_FILES.end());
            for (std::string& name : allowed)
                name = Lower(name);

            std::vector<std::filesystem::path> loose;
            std::error_code                    error;
            for (auto it = std::filesystem::recursive_directory_iterator(outDir, error);
                 !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
            {
                if (!it->is_regular_file(error))
                    continue;
                const std::filesystem::path relative = it->path().lexically_relative(outDir);
                const bool atRoot = !relative.has_parent_path();
                if (!atRoot || std::find(allowed.begin(), allowed.end(), Lower(relative.string())) == allowed.end())
                    loose.push_back(it->path());
            }
            std::sort(loose.begin(), loose.end());
            return loose;
        }

        // Pack: content into the staging folder and then the archive, runtime files and licences loose.
        void CookPacked(const CookPlan& plan, const std::filesystem::path& outDir, PackageResult& result)
        {
            CookPlan content;
            CookPlan root;
            for (const CookFile& file : plan.Files)
                (IsRootFile(file) ? root : content).Files.push_back(file);
            content.Textures = plan.Textures;

            const std::filesystem::path staging = PackageStagingDir(outDir);
            const CookResult            cooked  = CookPackage(content, staging);
            AddCounts(result, cooked);
            if (!result.Errors.empty())
                return;
            // Cooked over a loose package, this removes the content its manifest lists.
            AddCounts(result, CookPackage(root, outDir));
            if (!result.Errors.empty())
                return;

            std::error_code error;
            const bool      changed = cooked.Copied != 0 || cooked.Removed != 0 || cooked.TexturesCompressed != 0 ||
                                 !std::filesystem::is_regular_file(outDir / FS::PACKAGE_ARCHIVE_NAME, error);
            if (changed)
            {
                result.ArchiveWritten = WriteArchive(content, staging, outDir, result.Errors);
                if (!result.ArchiveWritten)
                {
                    // Forget the staging cook, so the next package copies everything and writes the archive.
                    std::filesystem::remove(staging / MANIFEST_FILE_NAME, error);
                    return;
                }
            }
            RemoveEmptyFolders(outDir);
            for (const std::filesystem::path& file : FindLooseFiles(outDir))
                result.Errors.push_back("A packed package must not contain " + file.string() + ".");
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
            // An earlier packed package's archive would win over the loose files Game.exe now has.
            std::error_code error;
            if (std::filesystem::remove(desc.OutDir / FS::PACKAGE_ARCHIVE_NAME, error))
                ++result.Removed;
        }
        if (!result.Errors.empty())
            return result;

        for (const std::filesystem::path& file : FindForbiddenPackageFiles(desc.OutDir))
            result.Errors.push_back("The package must not contain " + file.string() + ".");
        return result;
    }
}
