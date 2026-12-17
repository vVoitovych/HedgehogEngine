#include "FbxScene.hpp"

#include "Logger/api/Logger.hpp"

#include <fstream>
#include <vector>

namespace ContentLoader
{
    namespace
    {
        // What each of ufbx's two allocators may take for a file of a size: far more than any real file needs,
        // so that a malformed one of a few kilobytes is refused instead of exhausting the machine's memory.
        constexpr size_t MEMORY_ALLOWANCE          = size_t{ 256 } << 20;
        constexpr size_t MEMORY_ALLOWANCE_PER_BYTE = 100;
    }

    FbxScene LoadFbxScene(const std::string& path, FbxImages images)
    {
        std::ifstream        file(path, std::ios::binary | std::ios::ate);
        const std::streamoff size = file ? static_cast<std::streamoff>(file.tellg()) : -1;
        std::vector<char>    bytes(size > 0 ? static_cast<size_t>(size) : 0);
        file.seekg(0);
        if (size < 0 || !file.read(bytes.data(), size))
        {
            LOGERROR("Failed to read FBX [", path, "]");
            return nullptr;
        }

        ufbx_load_opts options{};
        // ufbx reads OBJ too, and by default goes by the content, whatever the file is called.
        options.file_format            = UFBX_FILE_FORMAT_FBX;
        options.no_format_from_content = true;
        options.ignore_embedded        = images == FbxImages::Skip;
        // Animation is read even for a mesh: whether a bone's scale moves decides if ufbx splits it in two (see
        // FbxSkin), and the mesh and its clips must have the same joints.

        const size_t memoryLimit              = MEMORY_ALLOWANCE + bytes.size() * MEMORY_ALLOWANCE_PER_BYTE;
        options.temp_allocator.memory_limit   = memoryLimit;
        options.result_allocator.memory_limit = memoryLimit;

        options.target_axes        = ufbx_axes_right_handed_y_up;
        options.target_unit_meters = 1.0f;
        options.space_conversion   = UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY;
        // A left-handed file is mirrored, and its corner order reversed to match; without an axis ufbx
        // would only turn it.
        options.handedness_conversion_axis = UFBX_MIRROR_AXIS_X;
        // geometry_to_world applies a node's geometric transform, so it is not baked in: ufbx would
        // leave the winding of a mirrored one inside out.
        options.geometry_transform_handling = UFBX_GEOMETRY_TRANSFORM_HANDLING_PRESERVE;
        options.inherit_mode_handling       = UFBX_INHERIT_MODE_HANDLING_HELPER_NODES;
        options.generate_missing_normals    = true;
        // Blender writes its roughness, metallic and alpha into a Phong material, and ufbx by default reads them as such.
        options.use_blender_pbr_material = true;

        ufbx_error error{};
        FbxScene   scene(ufbx_load_memory(bytes.data(), bytes.size(), &options, &error));
        if (!scene)
        {
            const std::string description(error.description.data, error.description.length);
            const std::string detail(error.info, error.info_length);
            LOGERROR("Failed to load FBX [", path, "]: ", description, detail.empty() ? "" : " (" + detail + ")");
        }
        return scene;
    }
}
