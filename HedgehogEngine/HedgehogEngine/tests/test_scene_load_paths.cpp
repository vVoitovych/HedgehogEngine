#include "doctest/doctest/doctest.h"

#include "HedgehogEngine/api/EngineContext.hpp"
#include "HedgehogEngine/api/Scene/SceneManager.hpp"

#include "FileSystem/api/FileSystem.hpp"
#include "FileSystem/api/FileSystemManager.hpp"
#include "FileSystem/tests/test_helpers.hpp"
#include "Logger/api/Logger.hpp"

#include <memory>
#include <string>

using namespace HedgehogEngine;

namespace
{
    class LogCapture
    {
    public:
        LogCapture()
            : m_Sink(EngineLogger::Logger::Instance().AddSink([this](EngineLogger::LogLevel, const std::string& line)
                                                               { m_Text += line + '\n'; }))
        {
        }
        ~LogCapture() { EngineLogger::Logger::Instance().RemoveSink(m_Sink); }

        LogCapture(const LogCapture&)            = delete;
        LogCapture& operator=(const LogCapture&) = delete;

        [[nodiscard]] bool Has(const std::string& fragment) const { return m_Text.find(fragment) != std::string::npos; }

    private:
        std::string m_Text;
        int         m_Sink = 0;
    };

    // An engine with scenes:// mounted at a temporary folder holding Two.yaml, a scene of two
    // game objects, while the running world is a fresh one.
    struct SceneFolder
    {
        TempDir       Dir;
        EngineContext Context;
        SceneManager& Scenes = Context.GetSceneManager();

        SceneFolder()
        {
            auto fs = std::make_unique<FS::FileSystem>();
            REQUIRE(fs->RegisterPath("scenes://", Dir.Path()));
            REQUIRE(Context.GetFileSystem().Register(std::move(fs)));

            (void)Scenes.CreateGameObject();
            (void)Scenes.CreateGameObject();
            REQUIRE(Scenes.SaveScene((Dir.Path() / "Two.yaml").string()));
            Scenes.ResetScene();
        }
    };
}

TEST_CASE("SceneManager::LoadScene - a virtual path and a disk path load the same world and scene path")
{
    SceneFolder byVirtual;
    REQUIRE(byVirtual.Scenes.LoadScene("scenes://Two.yaml"));

    SceneFolder byDisk;
    REQUIRE(byDisk.Scenes.LoadScene((byDisk.Dir.Path() / "Two.yaml").string()));

    CHECK(byVirtual.Scenes.GetScenePath() == "scenes://Two.yaml");
    CHECK(byDisk.Scenes.GetScenePath() == "scenes://Two.yaml");
    CHECK(byVirtual.Scenes.GetSceneName() == byDisk.Scenes.GetSceneName());
    CHECK(byVirtual.Scenes.CaptureSnapshot().Yaml == byDisk.Scenes.CaptureSnapshot().Yaml);
}

TEST_CASE("SceneManager::LoadScene - an unknown mount and a missing file fail with a log and keep the world")
{
    SceneFolder folder;
    REQUIRE(folder.Scenes.LoadScene("scenes://Two.yaml"));
    const std::string loaded = folder.Scenes.CaptureSnapshot().Yaml;

    SUBCASE("unknown mount")
    {
        LogCapture log;
        CHECK_FALSE(folder.Scenes.LoadScene("nowhere://Two.yaml"));
        CHECK(log.Has("No FileSystem owns virtual path"));
        CHECK(log.Has("nowhere://Two.yaml"));
        CHECK_FALSE(log.Has("file does not exist"));
    }
    SUBCASE("missing file under a known mount")
    {
        LogCapture log;
        CHECK_FALSE(folder.Scenes.LoadScene("scenes://Missing.yaml"));
        CHECK(log.Has("file does not exist"));
        CHECK(log.Has("scenes://Missing.yaml"));
    }
    SUBCASE("disk path under no mount")
    {
        TempDir    elsewhere;
        LogCapture log;
        CHECK_FALSE(folder.Scenes.LoadScene((elsewhere.Path() / "Two.yaml").string()));
        CHECK(log.Has("not under any registered mount"));
    }

    CHECK(folder.Scenes.GetScenePath() == "scenes://Two.yaml");
    CHECK(folder.Scenes.CaptureSnapshot().Yaml == loaded);
}

TEST_CASE("SceneManager::LoadScene - every spelling of one virtual path gives one scene path")
{
    for (const std::string spelling : { "scenes://Two.yaml", "scenes://./Two.yaml", "scenes://.//Two.yaml" })
    {
        CAPTURE(spelling);
        SceneFolder folder;
        REQUIRE(folder.Scenes.LoadScene(spelling));
        CHECK(folder.Scenes.GetScenePath() == "scenes://Two.yaml");
    }
}
