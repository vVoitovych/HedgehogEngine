project "GameTest"
    kind "ConsoleApp"
    language "C++"
    cppdialect "C++20"

    -- Game.exe is an executable, so its EmbeddedKeys and GameContent are compiled here directly.
    -- test_keys.rc gives this executable a key resource of its own, so reading one is tested on a
    -- real module.
    files { "**.hpp", "**.cpp", "**.rc", "../EmbeddedKeys.hpp", "../EmbeddedKeys.cpp",
            "../GameContent.hpp", "../GameContent.cpp" }

    includedirs
    {
        "../../ThirdParty",
        "../..",           -- "FileSystem/api/...", "Logger/api/..."
        "..",              -- "EmbeddedKeys.hpp", "GameContent.hpp"
        "../../FileSystem/tests",
        "."
    }

    links
    {
        "FileSystem",
        "Logger"
    }

    targetdir (BinariesDir)
    objdir    (IntermediatesDir)

    filter "system:windows"
        systemversion "latest"

    filter "configurations:Debug"
        defines  { "DEBUG" }
        runtime  "Debug"
        symbols  "On"

    filter "configurations:Release"
        defines  { "RELEASE" }
        runtime  "Release"
        optimize "On"
