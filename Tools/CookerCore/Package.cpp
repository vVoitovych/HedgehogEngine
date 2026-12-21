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
        // what they were (the hashes of the staging manifest, the archive, the binaries' Game.exe and the
        // package's Game.exe), so an interrupted pack, a replaced file or a rebuilt Game.exe makes both
        // again. No key is in it.
        constexpr const char* ARCHIVE_STAMP_FILE_NAME = "archive.stamp";
        constexpr const char* LOGS_FOLDER_NAME        = "logs"; // where Game.exe keeps a crashed run's log
        constexpr const char* GAME_EXE_NAME           = "Game.exe";
        // A packed run writes the archive and the keyed Game.exe beside their places as <name>.new, then
        // swaps both in, keeping the previous ones as <name>.old until both are in place. The staging
        // folder's SWAP_PENDING_FILE_NAME marks a swap under way, so the run after an interrupted one puts
        // the previous pair back whole, never half of each.
        constexpr const char* NEW_SUFFIX             = ".new";
        constexpr const char* OLD_SUFFIX             = ".old";
        constexpr const char* SWAP_PENDING_FILE_NAME = "swap.pending";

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
        std::optional<std::string> CurrentStamp(const std::filesystem::path& staging,
                                                const std::filesystem::path& outDir,
                                                const std::filesystem::path& sourceExe)
        {
            // The archive's hash, not its size: archives of the same content under other keys are as big.
            const std::optional<std::string> manifest = HashFile(staging / MANIFEST_FILE_NAME);
            const std::optional<std::string> archive  = HashFile(outDir / FS::PACKAGE_ARCHIVE_NAME);
            const std::optional<std::string> source   = HashFile(sourceExe);
            const std::optional<std::string> packaged = HashFile(outDir / GAME_EXE_NAME);
            if (!manifest || !archive || !source || !packaged)
            {
                return std::nullopt;
            }
            return *manifest + " " + *archive + " " + *source + " " + *packaged;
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

        // The marker a swap writes before it moves anything: for each of SwappedFiles, its name and
        // whether it existed, then "end". Recovery goes by this record, never by what is missing.
        std::optional<std::array<bool, 2>> ReadSwapMarker(const std::filesystem::path& marker,
                                                          const std::filesystem::path& outDir)
        {
            std::ifstream                              in(marker, std::ios::binary);
            const std::array<std::filesystem::path, 2> files = SwappedFiles(outDir);
            std::array<bool, 2>                        existed{};
            for (size_t i = 0; i < files.size(); ++i)
            {
                std::string name;
                int         flag = -1;
                if (!(in >> name >> flag) || name != ToText(files[i].filename()) || (flag != 0 && flag != 1))
                {
                    return std::nullopt;
                }
                existed[i] = flag == 1;
            }
            std::string end;
            if (!(in >> end) || end != "end")
            {
                return std::nullopt;
            }
            return existed;
        }

        // The first .old a finished swap left beside the archive or Game.exe, if any. A swap starts only
        // without one, so an .old under a swap marker is always the one that swap made.
        std::optional<std::filesystem::path> FindLeftoverOld(const std::filesystem::path& outDir,
                                                             std::error_code&             error)
        {
            for (const std::filesystem::path& file : SwappedFiles(outDir))
            {
                const std::filesystem::path old = WithSuffix(file, OLD_SUFFIX);
                if (std::filesystem::exists(old, error) || error)
                {
                    return old;
                }
            }
            return std::nullopt;
        }

        // Clears what a pack left beside the archive and Game.exe. Under a complete swap marker the swap
        // stopped part-way, so the pair it replaced comes back whole: a file that existed gets its .old
        // back if it was moved aside (else it was never moved), and one that did not exist is removed.
        // Running it again under the same marker changes nothing more. Then the .new files go; without
        // a marker (or with one written only in part, before anything moved), so do .old files a
        // finished swap could not remove, with a warning when one still cannot be (Windows renames a
        // running Game.exe but does not delete it). False, with the reason in result's errors, when the
        // previous pair cannot be put back or the marker cannot be checked or removed.
        bool RecoverSwap(const std::filesystem::path& outDir, const std::filesystem::path& staging,
                         PackageResult& result)
        {
            const std::filesystem::path marker = staging / SWAP_PENDING_FILE_NAME;
            std::error_code             error;
            const bool                  pending = !staging.empty() && std::filesystem::exists(marker, error);
            if (error)
            {
                result.Errors.push_back(ToText(marker) + " cannot be checked: " + error.message() + ".");
                return false;
            }
            const std::optional<std::array<bool, 2>> existed =
                pending ? ReadSwapMarker(marker, outDir) : std::nullopt;
            if (pending && !existed)
            {
                // Written only in part, so nothing had moved, and any .old is a finished swap's; unless the
                // journal was lost after the renames (a power cut). Then guessing could pair halves: stop.
                std::error_code oldError;
                if (FindLeftoverOld(outDir, oldError))
                {
                    result.Errors.push_back(ToText(marker) + " cannot be read, and an .old is beside " +
                                            ToText(outDir / GAME_EXE_NAME) + " or " +
                                            ToText(outDir / FS::PACKAGE_ARCHIVE_NAME) +
                                            ": put back the pair that plays, remove the marker, and package again.");
                    return false;
                }
            }
            const std::array<std::filesystem::path, 2> files    = SwappedFiles(outDir);
            bool                                       restored = true;
            for (size_t i = 0; i < files.size(); ++i)
            {
                const std::filesystem::path newer = WithSuffix(files[i], NEW_SUFFIX);
                const std::filesystem::path old   = WithSuffix(files[i], OLD_SUFFIX);
                std::error_code             step;
                if (existed)
                {
                    if ((*existed)[i])
                    {
                        if (std::filesystem::exists(old, step))
                        {
                            std::filesystem::remove(files[i], step);
                            if (!step)
                            {
                                std::filesystem::rename(old, files[i], step);
                            }
                        }
                    }
                    else
                    {
                        std::filesystem::remove(files[i], step); // swapped in where there was none
                    }
                    if (step)
                    {
                        result.Errors.push_back(ToText(files[i]) + " cannot be put back as it was before the swap: " +
                                                step.message() + ".");
                        restored = false;
                        continue;
                    }
                }
                std::filesystem::remove(newer, step);
                if (!existed)
                {
                    std::filesystem::remove(old, step);
                    if (step)
                    {
                        result.Warnings.push_back(ToText(old) + " cannot be removed yet (" + step.message() +
                                                  "); close the game, and the next package removes it.");
                    }
                }
            }
            if (pending && restored)
            {
                std::filesystem::remove(marker, error);
                if (error)
                {
                    result.Errors.push_back(ToText(marker) + " cannot be removed: " + error.message() + ".");
                    return false;
                }
            }
            return restored;
        }

        // Puts each <file>.new in place of <file>, the previous one kept as <file>.old, under the swap
        // marker. Refused while an .old is left. On a failure, puts the previous pair back (RecoverSwap)
        // and returns false with the reason in result's errors; an .old that cannot be removed
        // afterwards is a warning.
        bool SwapIn(const std::filesystem::path& outDir, const std::filesystem::path& staging, PackageResult& result)
        {
            const std::array<std::filesystem::path, 2> files = SwappedFiles(outDir);
            std::error_code                            error;
            if (const std::optional<std::filesystem::path> old = FindLeftoverOld(outDir, error))
            {
                result.Errors.push_back(error ? ToText(*old) + " cannot be checked: " + error.message() + "."
                                              : ToText(*old) + " is still there (is the game running?): close the game "
                                                               "and package again.");
                return false;
            }
            std::array<bool, 2> existed{};
            for (size_t i = 0; i < files.size(); ++i)
            {
                existed[i] = std::filesystem::exists(files[i], error);
                if (error)
                {
                    result.Errors.push_back(ToText(files[i]) + " cannot be checked: " + error.message() + ".");
                    return false;
                }
            }

            const std::filesystem::path marker = staging / SWAP_PENDING_FILE_NAME;
            {
                std::ofstream out(marker, std::ios::binary | std::ios::trunc);
                for (size_t i = 0; i < files.size(); ++i)
                {
                    out << ToText(files[i].filename()) << ' ' << (existed[i] ? 1 : 0) << '\n';
                }
                out << "end\n";
                out.flush();
                if (!out)
                {
                    out.close();
                    std::filesystem::remove(marker, error);
                    result.Errors.push_back(ToText(marker) + " cannot be written.");
                    return false;
                }
            }
            for (size_t i = 0; i < files.size(); ++i)
            {
                if (existed[i])
                {
                    std::filesystem::rename(files[i], WithSuffix(files[i], OLD_SUFFIX), error);
                }
                if (!error)
                {
                    std::filesystem::rename(WithSuffix(files[i], NEW_SUFFIX), files[i], error);
                }
                if (error)
                {
                    result.Errors.push_back(ToText(files[i]) + " cannot be replaced (is the game running?): " +
                                            error.message() + ". The previous package is kept.");
                    RecoverSwap(outDir, staging, result);
                    return false;
                }
            }
            std::filesystem::remove(marker, error);
            if (error)
            {
                // Left in place, the marker would have the next run undo this swap: undo it now instead
                // (and if the marker still stays, it records the pair now in place, so it stays).
                result.Errors.push_back(ToText(marker) + " cannot be removed: " + error.message() +
                                        ". The previous package is kept.");
                RecoverSwap(outDir, staging, result);
                return false;
            }
            for (const std::filesystem::path& file : files)
            {
                const std::filesystem::path old = WithSuffix(file, OLD_SUFFIX);
                std::filesystem::remove(old, error);
                if (error)
                {
                    result.Warnings.push_back(ToText(old) + " cannot be removed yet (" + error.message() +
                                              "); close the game, and the next package removes it.");
                }
            }
            return true;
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
            // A swap's .old files that could not be removed yet (SwapIn warns; the next pack refuses until they go).
            for (const std::filesystem::path& file : SwappedFiles(outDir))
            {
                allowed.push_back(WithSuffix(file.filename(), OLD_SUFFIX).wstring());
            }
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

            // The archive and Game.exe are made beside their places (as .new) and the runtime files and
            // licences copied before anything is replaced or removed; the swap comes next, and only then
            // does the content of an earlier loose package go. A failure on the way keeps the package
            // playing: the previous pair and, over a loose package, its content.
            std::error_code error;
            std::filesystem::create_directories(outDir, error);
            if (!RecoverSwap(outDir, staging, result))
            {
                return;
            }
            if (const std::optional<std::filesystem::path> old = FindLeftoverOld(outDir, error))
            {
                result.Errors.push_back(error ? ToText(*old) + " cannot be checked: " + error.message() + "."
                                              : ToText(*old) + " is still there (is the game running?): close the game "
                                                               "and package again.");
                return;
            }
            const std::optional<std::string> stamp   = ReadStamp(staging);
            const bool                       current = stamp && stamp == CurrentStamp(staging, outDir, sourceExe);
            if (!current)
            {
                std::filesystem::remove(staging / ARCHIVE_STAMP_FILE_NAME, error);
                if (error)
                {
                    result.Errors.push_back(ToText(staging / ARCHIVE_STAMP_FILE_NAME) + " cannot be removed: " +
                                            error.message() + ".");
                    return;
                }
                if (!WriteKeyedPair(content, staging, outDir, sourceExe, result.Errors))
                {
                    RecoverSwap(outDir, staging, result);
                    return;
                }
            }

            // Game.exe is the packager's, not the cook's: never copied, listed or removed by it.
            CookOptions copyOnly;
            copyOnly.RemoveStale = false;
            copyOnly.Unmanaged   = { GAME_EXE_NAME };
            AddCounts(result, CookPackage(root, outDir, copyOnly));
            if (!result.Errors.empty())
            {
                RecoverSwap(outDir, staging, result);
                return;
            }

            if (!current)
            {
                result.ArchiveWritten = SwapIn(outDir, staging, result);
                if (!result.ArchiveWritten)
                {
                    return;
                }
            }

            // Now the content an earlier loose package's manifest lists goes, and then the folders that
            // removing it emptied (only those). Everything else is as the copy above left it.
            const std::vector<std::filesystem::path> held = ListNonEmptyFolders(outDir);
            CookOptions                              removeStale;
            removeStale.Unmanaged     = { GAME_EXE_NAME };
            const CookResult removed  = CookPackage(root, outDir, removeStale);
            result.Removed           += removed.Removed;
            result.Errors.insert(result.Errors.end(), removed.Errors.begin(), removed.Errors.end());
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

            if (!current)
            {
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
            // What an interrupted packed run left goes first, so it is not shipped loose.
            if (!RecoverSwap(desc.OutDir, PackageStagingDir(desc.OutDir), result))
            {
                return result;
            }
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
