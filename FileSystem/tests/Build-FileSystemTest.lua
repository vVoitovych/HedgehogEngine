project "FileSystemTest"
    kind "ConsoleApp"
    language "C++"
    cppdialect "C++20"

    -- Crypto is private to FileSystem and not exported, so the test compiles it directly.
    files { "**.hpp", "**.cpp", "../src/Crypto.hpp", "../src/Crypto.cpp" }

    includedirs
    {
        "../../ThirdParty",
        "../..",           -- so "FileSystem/api/..." resolves
        "."
    }

    links
    {
        "FileSystem",
        "Logger",
        "bcrypt"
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
