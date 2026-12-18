#include "GltfModel.hpp"

#include "MaterialPath.hpp"
#include "ModelFile.hpp"

#include "Logger/api/Logger.hpp"

#define TINYGLTF_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "ThirdParty/tinygltf/tiny_gltf.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <cstddef>
#include <filesystem>
#include <limits>
#include <optional>
#include <vector>

namespace ContentLoader
{
    namespace
    {
        bool HasExtension(const std::string& path, const std::string& extension)
        {
            std::string actual = std::filesystem::path(path).extension().string();
            std::transform(actual.begin(), actual.end(), actual.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return actual == extension;
        }

        // Every node reachable from the default scene (or the first one). Empty when the file has
        // no scene, in which case every node counts as in the scene.
        std::set<int> SceneNodes(const tinygltf::Model& model)
        {
            std::set<int> nodes;
            if (model.scenes.empty())
                return nodes;
            const size_t     scene   = model.defaultScene >= 0 ? static_cast<size_t>(model.defaultScene) : 0;
            std::vector<int> pending = model.scenes[std::min(scene, model.scenes.size() - 1)].nodes;
            while (!pending.empty())
            {
                const int node = pending.back();
                pending.pop_back();
                if (node < 0 || node >= static_cast<int>(model.nodes.size()) || !nodes.insert(node).second)
                    continue;
                pending.insert(pending.end(), model.nodes[node].children.begin(), model.nodes[node].children.end());
            }
            return nodes;
        }

        // What tinygltf's file callbacks read through: every external file (a .bin, an image) is
        // named by its URI, already percent-decoded by tinygltf, and resolved next to the model.
        // tinygltf asks a file's size before reading it; the bytes read for the size are handed to
        // the read that follows and released then, not kept for the rest of the parse.
        class GltfFiles
        {
        public:
            GltfFiles(const FS::FileSystemManager& fileSystem, std::string modelPath)
                : m_FileSystem(fileSystem)
                , m_ModelPath(std::move(modelPath))
            {
            }

            std::string Resolve(const std::string& uri) const { return ResolveNextTo(m_ModelPath, uri); }

            bool IsFile(const std::string& uri) const { return m_FileSystem.IsFile(Resolve(uri)); }

            std::optional<size_t> Size(const std::string& uri)
            {
                const std::string path = Resolve(uri);
                if (path != m_PendingPath)
                {
                    std::optional<std::vector<std::byte>> bytes = ReadModelFile(m_FileSystem, path);
                    if (!bytes)
                    {
                        return std::nullopt;
                    }
                    m_PendingPath  = path;
                    m_PendingBytes = std::move(*bytes);
                }
                return m_PendingBytes.size();
            }

            bool Take(const std::string& uri, std::vector<unsigned char>& out)
            {
                if (!Size(uri))
                {
                    return false;
                }
                const auto* begin = reinterpret_cast<const unsigned char*>(m_PendingBytes.data());
                out.assign(begin, begin + m_PendingBytes.size());
                m_PendingPath.clear();
                std::vector<std::byte>().swap(m_PendingBytes);
                return true;
            }

        private:
            const FS::FileSystemManager& m_FileSystem;
            std::string                  m_ModelPath;
            std::string                  m_PendingPath;
            std::vector<std::byte>       m_PendingBytes;
        };

        void CannotRead(std::string* err, const GltfFiles& files, const std::string& uri)
        {
            if (err != nullptr)
            {
                *err += "cannot read '" + files.Resolve(uri) + "'";
            }
        }

        tinygltf::FsCallbacks MakeFsCallbacks(GltfFiles& files)
        {
            tinygltf::FsCallbacks callbacks{};
            callbacks.user_data  = &files;
            callbacks.FileExists = [](const std::string& uri, void* data)
            { return static_cast<const GltfFiles*>(data)->IsFile(uri); };
            // A URI is already as expanded as it gets: there is no home folder or environment in a virtual path.
            callbacks.ExpandFilePath = [](const std::string& uri, void*) { return uri; };
            callbacks.ReadWholeFile  = [](std::vector<unsigned char>* out, std::string* err, const std::string& uri,
                                         void* data)
            {
                auto& files = *static_cast<GltfFiles*>(data);
                if (!files.Take(uri, *out))
                {
                    CannotRead(err, files, uri);
                    return false;
                }
                return true;
            };
            callbacks.WriteWholeFile = [](std::string* err, const std::string&, const std::vector<unsigned char>&, void*)
            {
                if (err != nullptr)
                {
                    *err += "glTF files are only read";
                }
                return false;
            };
            callbacks.GetFileSizeInBytes = [](size_t* size, std::string* err, const std::string& uri, void* data)
            {
                auto&                       files = *static_cast<GltfFiles*>(data);
                const std::optional<size_t> found = files.Size(uri);
                if (!found)
                {
                    CannotRead(err, files, uri);
                    return false;
                }
                *size = *found;
                return true;
            };
            return callbacks;
        }
    }

    bool LoadGltfModel(const std::string& path, const FS::FileSystemManager& fileSystem, tinygltf::Model& model,
                       bool decodeImages)
    {
        const std::optional<std::vector<std::byte>> bytes = ReadModelFile(fileSystem, path);
        if (!bytes)
        {
            LOGERROR("Failed to read GLTF [", path, "]");
            return false;
        }
        if (bytes->size() > std::numeric_limits<unsigned int>::max())
        {
            LOGERROR("Failed to load GLTF [", path, "]: the file is too large");
            return false;
        }

        GltfFiles          files(fileSystem, path);
        tinygltf::TinyGLTF loader;
        std::string        err, warn;
        if (!loader.SetFsCallbacks(MakeFsCallbacks(files), &err))
        {
            LOGERROR("Failed to load GLTF [", path, "]: ", err);
            return false;
        }
        if (!decodeImages)
            loader.SetImageLoader([](tinygltf::Image*, const int, std::string*, std::string*, int, int, const unsigned char*,
                                     int, void*) { return true; },
                                  nullptr);

        // An empty base folder: the callbacks get each URI as written and resolve it next to the model.
        const auto*        data   = reinterpret_cast<const unsigned char*>(bytes->data());
        const auto         length = static_cast<unsigned int>(bytes->size());
        const bool success = HasExtension(path, ".glb")
                                 ? loader.LoadBinaryFromMemory(&model, &err, &warn, data, length, "")
                                 : loader.LoadASCIIFromString(&model, &err, &warn, reinterpret_cast<const char*>(data),
                                                              length, "");
        if (!success)
            LOGERROR("Failed to load GLTF [", path, "]: ", err, " ", warn);
        return success;
    }

    double ReadComponent(const unsigned char* data, int componentType, bool normalized)
    {
        switch (componentType)
        {
        case TINYGLTF_COMPONENT_TYPE_FLOAT:
        {
            float value;
            std::memcpy(&value, data, sizeof(value));
            return value;
        }
        case TINYGLTF_COMPONENT_TYPE_BYTE:
        {
            const auto value = static_cast<int8_t>(data[0]);
            return normalized ? std::max(value / 127.0, -1.0) : value;
        }
        case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
            return normalized ? data[0] / 255.0 : data[0];
        case TINYGLTF_COMPONENT_TYPE_SHORT:
        {
            int16_t value;
            std::memcpy(&value, data, sizeof(value));
            return normalized ? std::max(value / 32767.0, -1.0) : value;
        }
        case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
        {
            uint16_t value;
            std::memcpy(&value, data, sizeof(value));
            return normalized ? value / 65535.0 : value;
        }
        case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
        {
            uint32_t value;
            std::memcpy(&value, data, sizeof(value));
            return value;
        }
        default:
            return 0.0;
        }
    }

    std::string NodeLabel(const tinygltf::Model& model, int node)
    {
        const std::string& name = model.nodes[node].name;
        return (name.empty() ? std::string("unnamed") : "'" + name + "'") + " (node " + std::to_string(node) + ")";
    }

    int FindSkin(const tinygltf::Model& model, const std::string& path, std::set<int>& skinnedMeshes)
    {
        int  skin          = -1;
        bool warnedAnother = false;
        for (const tinygltf::Node& node : model.nodes)
        {
            if (node.mesh < 0 || node.skin < 0 || node.skin >= static_cast<int>(model.skins.size()))
                continue;
            if (skin < 0)
                skin = node.skin;
            if (node.skin == skin)
            {
                skinnedMeshes.insert(node.mesh);
            }
            else if (!warnedAnother)
            {
                LOGWARNING("GLTF [" + path + "] uses more than one skin; only the first is loaded");
                warnedAnother = true;
            }
        }
        return skin;
    }

    std::optional<GltfJointOrder> OrderSkinJoints(const tinygltf::Model& model, const tinygltf::Skin& skin,
                                                  const std::string& path)
    {
        const std::vector<int>& joints = skin.joints;
        if (joints.empty())
        {
            LOGERROR("Skin of GLTF [" + path + "] has no joints");
            return std::nullopt;
        }

        const std::set<int> sceneNodes = SceneNodes(model);
        std::vector<int>    nodeParent(model.nodes.size(), -1);
        for (size_t node = 0; node < model.nodes.size(); ++node)
            for (const int child : model.nodes[node].children)
                if (child >= 0 && child < static_cast<int>(model.nodes.size()))
                    nodeParent[child] = static_cast<int>(node);

        GltfJointOrder result;
        result.JointOfNode.assign(model.nodes.size(), -1);
        for (size_t joint = 0; joint < joints.size(); ++joint)
        {
            const int node = joints[joint];
            if (node < 0 || node >= static_cast<int>(model.nodes.size()))
            {
                LOGERROR("Skin joint " + std::to_string(joint) + " of GLTF [" + path + "] refers to node " +
                         std::to_string(node) + ", which does not exist");
                return std::nullopt;
            }
            if (!sceneNodes.empty() && !sceneNodes.contains(node))
            {
                LOGERROR("Skin joint " + NodeLabel(model, node) + " of GLTF [" + path + "] is not in the scene");
                return std::nullopt;
            }
            result.JointOfNode[node] = static_cast<int>(joint);
        }

        // The walk up is bounded, so a file whose nodes form a cycle fails rather than hangs.
        result.Parent.assign(joints.size(), -1);
        for (size_t joint = 0; joint < joints.size(); ++joint)
        {
            int node = nodeParent[joints[joint]];
            for (size_t steps = 0; node >= 0 && result.JointOfNode[node] < 0; ++steps)
            {
                if (steps > model.nodes.size())
                {
                    LOGERROR("Skin joint " + NodeLabel(model, joints[joint]) + " of GLTF [" + path +
                             "] has a cycle among its ancestors");
                    return std::nullopt;
                }
                node = nodeParent[node];
            }
            result.Parent[joint] = node >= 0 ? result.JointOfNode[node] : -1;
        }

        // Parents first: a joint is placed once its parent is, and each pass places at least one.
        std::vector<int> placedAt(joints.size(), -1);
        while (result.Order.size() < joints.size())
        {
            const size_t before = result.Order.size();
            for (size_t joint = 0; joint < joints.size(); ++joint)
            {
                if (placedAt[joint] >= 0 || (result.Parent[joint] >= 0 && placedAt[result.Parent[joint]] < 0))
                    continue;
                placedAt[joint] = static_cast<int>(result.Order.size());
                result.Order.push_back(static_cast<int>(joint));
            }
            if (result.Order.size() == before)
            {
                LOGERROR("Skin of GLTF [" + path + "] has joints that are their own ancestors");
                return std::nullopt;
            }
        }

        result.Remap.resize(joints.size());
        for (size_t index = 0; index < result.Order.size(); ++index)
            result.Remap[result.Order[index]] = static_cast<uint32_t>(index);
        return result;
    }
}
