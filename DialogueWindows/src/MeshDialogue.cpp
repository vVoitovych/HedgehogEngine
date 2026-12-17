#include "api/MeshDialogue.hpp"

#include "tinyfiledialogs/tinyfiledialogs.h"

namespace DialogueWindows
{
    constexpr int meshFilterNum = 4;
    char const* meshFilterPatterns[meshFilterNum] = { "*.obj", "*.gltf", "*.glb", "*.fbx" };

    char* MeshOpenDialogue()
    {
        return tinyfd_openFileDialog(
            "Open mesh",
            "../",
            meshFilterNum,
            meshFilterPatterns,
            "mesh files (*.obj, *.gltf, *.glb, *.fbx)",
            1);
    }
}
