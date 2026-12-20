#include "doctest/doctest/doctest.h"

#include "test_engine_world.hpp"
#include "test_log_capture.hpp"

#include "HedgehogScripting/api/ScriptDebugger.hpp"
#include "HedgehogEngine/HedgehogSettings/api/LuaDebuggerSettings.hpp"

#include "FileSystem/api/PackArchive.hpp"
#include "FileSystem/api/PathUtils.hpp"
#include "FileSystem/tests/test_helpers.hpp"

#include <memory>

namespace
{
    // Makes a one-file archive the package for one test, then clears it.
    struct PackageOverride
    {
        explicit PackageOverride(const TempDir& dir)
        {
            FS::PackWriter writer;
            writer.Add("Project.yaml", dir.WriteFile("Project.yaml", "name: Packed\n"));
            REQUIRE(writer.Write(dir.Path() / FS::PACKAGE_ARCHIVE_NAME));
            auto archive = FS::PackArchive::Open(dir.Path() / FS::PACKAGE_ARCHIVE_NAME);
            REQUIRE(archive);
            FS::SetPackageArchive(std::move(archive));
        }
        ~PackageOverride() { FS::SetPackageArchive(nullptr); }
        PackageOverride(const PackageOverride&)            = delete;
        PackageOverride& operator=(const PackageOverride&) = delete;
    };

    HedgehogSettings::LuaDebuggerSettings Enabled()
    {
        HedgehogSettings::LuaDebuggerSettings settings;
        settings.Enabled = true;
        settings.Port    = 47613; // away from the default, so a running editor does not clash
        return settings;
    }
}

TEST_CASE("Script debugger - a packed game starts none, whatever the settings say")
{
    TempDir     dir;
    EngineWorld world;
    LogCapture  log;
    {
        const PackageOverride package(dir);
        const auto debugger = HedgehogScripting::StartScriptDebugger(world.Context, *world.Scripts,
                                                                     world.Context.GetFileSystem(), Enabled());
        CHECK(debugger == nullptr);
    }
    CHECK(log.Lines("this game is packed: no debugger is started").size() == 1);
}

TEST_CASE("Script debugger - without a package the settings decide")
{
    REQUIRE_FALSE(FS::GetPackageArchive());
    EngineWorld world;

    HedgehogSettings::LuaDebuggerSettings disabled = Enabled();
    disabled.Enabled                                = false;
    CHECK(HedgehogScripting::StartScriptDebugger(world.Context, *world.Scripts, world.Context.GetFileSystem(),
                                                 disabled) == nullptr);

    auto debugger = HedgehogScripting::StartScriptDebugger(world.Context, *world.Scripts,
                                                           world.Context.GetFileSystem(), Enabled());
    CHECK(debugger != nullptr);
    debugger.reset(); // before the world, as hosts do
}
