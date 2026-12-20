#include "Package.hpp"
#include "CookPlan.hpp"
#include "EmbedKeys.hpp"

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
        // Beside the staging manifest: what Game.hpak and the package's Game.exe were last made from and
        // what they were (the staging manifest's hash, the archive's size, the binaries' Game.exe hash and
        // the package's Game.exe hash), so an interrupted pack, a replaced file or a rebuilt Game.exe
        // makes both again. No key is in it.
        constexpr const char* ARCHIVE_STAMP_FILE_NAME = "archive.stamp";
        constexpr const char* LOGS_FOLDER_NAME        = "logs"; // where Game.exe keeps a crashed run's log
        constexpr const char* GAME_EXE_NAME           = "Game.exe";
        // A packed run writes the archive and the keyed Game.exe beside their places as <name>.new,
        // then swaps both in, keeping the previous ones as <name>.old until both are in place.
        constexpr const char* NEW_SUFFIX = ".new";
        constexpr const char* OLD_SUFFIX = ".old";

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

        // The stamp outDir's archive and Game.exe would have if they were made from staging and
        // sourceExe as they are now; nullopt when any of the four cannot be read.
        std::optional<std::string> CurrentStamp(const std::filesystem::path& staging, const std::filesystem::path& outDir,
                                                const std::filesystem::path& sourceExe)
        {
            const std::optional<std::string> manifest = HashFile(staging / MANIFEST_FILE_NAME);
            const std::optional<std::string> source   = HashFile(sourceExe);
            const std::optional<std::string> packaged = HashFile(outDir / GAME_EXE_NAME);
            std::error_code                  error;
            const uintmax_t size = std::filesystem::file_size(outDir / FS::PACKAGE_ARCHIVE_NAME, error);
            if (!manifest || !source || !packaged || error)
            {
                return std::nullopt;
            }
            return *manifest + " " + std::to_string(size) + " " + *source + " " + *packaged;
        }

        std::filesystem::path WithSuffix(const std::filesystem::path& path, const char* suffix)
        {
            std::filesystem::path result = path;
            result += suffix;
            return result;
        }

        // The archive and Game.exe a packed run puts in place together.
        std::array<std::filesystem::path, 2> SwappedFiles(const std::filesystem::path& outDir)
        {
            return { outDir / FS::PACKAGE_ARCHIVE_NAME, outDir / GAME_EXE_NAME };
        }

        // What an interrupted run left: a .new file goes; an .old file is put back where its file is
        // missing (the swap stopped between the two renames), else goes.
        void RecoverSwap(const std::filesystem::path& outDir)
        {
            for (const std::filesystem::path& file : SwappedFiles(outDir))
            {
                std::error_code error;
                std::filesystem::remove(WithSuffix(file, NEW_SUFFIX), error);
                const std::filesystem::path old = WithSuffix(file, OLD_SUFFIX);
                if (std::filesystem::exists(old, error))
                {
                    if (std::filesystem::exists(file, error))
                    {
                        std::filesystem::remove(old, error);
                    }
                    else
                    {
                        std::filesystem::rename(old, file, error);
                    }
                }
            }
        }

        // Puts each <file>.new in place of <file>, keeping a previous one as <file>.old until all are in;
        // on a failure, puts the previous ones back and returns false with the reason in errors.
        bool SwapIn(const std::filesystem::path& outDir, std::vector<std::string>& errors)
        {
            const std::array<std::filesystem::path, 2> files = SwappedFiles(outDir);
            size_t                                     moved = 0; // files whose .new is in place
            std::array<bool, 2>                        kept{};    // files whose previous one is .old
            std::error_code                            error;
            for (; moved < files.size(); ++moved)
            {
                const std::filesystem::path& file = files[moved];
                if (std::filesystem::exists(file, error))
                {
                    std::filesystem::rename(file, WithSuffix(file, OLD_SUFFIX), error);
                    if (error)
                    {
                        break;
                    }
                    kept[moved] = true;
                }
                std::filesystem::rename(WithSuffix(file, NEW_SUFFIX), file, error);
                if (error)
                {
                    break;
                }
            }
            if (moved == files.size())
            {
                for (const std::filesystem::path& file : files)
                {
                    std::filesystem::remove(WithSuffix(file, OLD_SUFFIX), error);
                }
                return true;
            }

            errors.push_back(ToText(files[moved]) + " cannot be replaced (is the game running?): " + error.message() +
                             ". The previous package is kept.");
            for (size_t i = 0; i <= moved && i < files.size(); ++i)
            {
                std::error_code undo;
                if (i < moved)
                {
                    std::filesystem::remove(files[i], undo); // the new one, now in place
                }
                if (kept[i])
                {
                    std::filesystem::rename(WithSuffix(files[i], OLD_SUFFIX), files[i], undo);
                }
                std::filesystem::remove(WithSuffix(files[i], NEW_SUFFIX), undo);
            }
            for (size_t i = moved + 1; i < files.size(); ++i)
            {
                std::error_code undo;
                std::filesystem::remove(WithSuffix(files[i], NEW_SUFFIX), undo);
            }
            return false;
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

        // Writes Game.hpak.new and Game.exe.new into outDir: the content plan's files in staging,
        // encrypted and signed with fresh secrets, and a copy of sourceExe carrying their keys. The
        // secrets are wiped when this returns: nothing stores or logs them. False, with the reason in
        // errors, when either cannot be written.
        bool WriteKeyedPair(const CookPlan& content, const std::filesystem::path& staging,
                            const std::filesystem::path& outDir, const std::filesystem::path& sourceExe,
                            std::vector<std::string>& errors)
        {
            const std::optional<FS::PackSecrets> secrets = FS::GeneratePackSecrets();
            if (!secrets)
            {
                errors.push_back("No archive keys could be made (see the log).");
                return false;
            }

            FS::PackWriter writer;
            for (const CookFile& file : content.Files)
            {
                writer.Add(file.Target.generic_string(), staging / file.Target);
            }
            for (const CompressedTextureFile& texture : content.Textures)
            {
                writer.Add(texture.Target.generic_string(), staging / texture.Target);
            }
            const std::filesystem::path archive = WithSuffix(outDir / FS::PACKAGE_ARCHIVE_NAME, NEW_SUFFIX);
            if (!writer.Write(archive, *secrets))
            {
                errors.push_back(ToText(archive) + " cannot be written (see the log).");
                return false;
            }

            const std::filesystem::path exe = WithSuffix(outDir / GAME_EXE_NAME, NEW_SUFFIX);
            std::error_code             error;
            if (!std::filesystem::copy_file(sourceExe, exe, std::filesystem::copy_options::overwrite_existing, error))
            {
                errors.push_back(ToText(exe) + " cannot be written: " + error.message() + ".");
                return false;
            }
            if (const std::string embedError = EmbedKeys(exe, secrets->Keys); !embedError.empty())
            {
                errors.push_back("The keys cannot be put into " + ToText(exe) + ": " + embedError + ".");
                return false;
            }
            const std::optional<FS::PackKeys> embedded = ReadEmbeddedKeys(exe);
            if (!embedded || embedded->Encryption != secrets->Keys.Encryption ||
                embedded->Verification != secrets->Keys.Verification)
            {
                errors.push_back("The keys put into " + ToText(exe) + " do not read back.");
                return false;
            }
            return true;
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

            // Game.exe is not cooked into outDir with the other root files: the package's copy carries the
            // keys, so it differs from the binaries' one, and the cook would copy the plain one back.
            CookPlan              content;
            CookPlan              root;
            std::filesystem::path sourceExe;
            for (const CookFile& file : plan.Files)
            {
                if (file.Target == GAME_EXE_NAME)
                {
                    sourceExe = file.Source;
                }
                else
                {
                    (IsRootFile(file) ? root : content).Files.push_back(file);
                }
            }
            content.Textures = plan.Textures;

            AddCounts(result, CookPackage(content, staging));
            if (!result.Errors.empty())
            {
                return;
            }

            // The archive and Game.exe are made beside their places (as .new) before anything in outDir is
            // replaced, so a failure here leaves the package as it was.
            std::error_code error;
            std::filesystem::create_directories(outDir, error);
            RecoverSwap(outDir);
            const std::optional<std::string> stamp   = ReadStamp(staging);
            const bool                       current = stamp && stamp == CurrentStamp(staging, outDir, sourceExe);
            if (!current)
            {
                std::filesystem::remove(staging / ARCHIVE_STAMP_FILE_NAME, error);
                if (!WriteKeyedPair(content, staging, outDir, sourceExe, result.Errors))
                {
                    RecoverSwap(outDir);
                    return;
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
                RecoverSwap(outDir);
                return;
            }

            if (!current)
            {
                result.ArchiveWritten = SwapIn(outDir, result.Errors);
                if (!result.ArchiveWritten)
                {
                    return;
                }
                // Without a stamp the package is still good: the next pack only makes both again.
                if (const std::optional<std::string> written = CurrentStamp(staging, outDir, sourceExe))
                {
                    std::ofstream out(staging / ARCHIVE_STAMP_FILE_NAME, std::ios::binary);
                    out << *written << '\n';
                }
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
