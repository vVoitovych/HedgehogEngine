#pragma once

#include "HedgehogMath/api/Matrix.hpp"
#include "HedgehogMath/api/Quaternion.hpp"
#include "HedgehogMath/api/Vector.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

// Test-only helper that writes small ASCII FBX 7.4 files in memory, so the loader tests need no asset files.
namespace FbxTest
{
    template<typename T>
    std::string Join(const std::vector<T>& values)
    {
        std::ostringstream text;
        text.precision(9);
        for (size_t i = 0; i < values.size(); ++i)
        {
            text << (i > 0 ? "," : "") << values[i];
        }
        return text.str();
    }

    template<typename T>
    std::string Array(const char* name, const std::vector<T>& values)
    {
        return std::string(name) + ": *" + std::to_string(values.size()) + " {\na: " + Join(values) + "\n}\n";
    }

    // A polygon mesh. Normals (xyz) and Uvs (uv) are one per polygon corner, Materials one per polygon;
    // each may be empty, which leaves it out of the file.
    struct FbxMesh
    {
        std::vector<HM::Vector3>      Positions;
        std::vector<std::vector<int>> Polygons;
        std::vector<float>            Normals;
        std::vector<float>            Uvs;
        std::vector<int>              Materials;
    };

    // A node's transform as FBX writes it: the Lcl properties, then the geometric ones that move only its mesh.
    struct FbxTransform
    {
        HM::Vector3 Translation          = HM::Vector3(0.0f, 0.0f, 0.0f);
        HM::Vector3 RotationDegrees      = HM::Vector3(0.0f, 0.0f, 0.0f);
        HM::Vector3 Scale                = HM::Vector3(1.0f, 1.0f, 1.0f);
        HM::Vector3 GeometricTranslation = HM::Vector3(0.0f, 0.0f, 0.0f);
        HM::Vector3 GeometricScale       = HM::Vector3(1.0f, 1.0f, 1.0f);
        // 2 ignores the parent's own scale, as Maya's joints do; FbxBuilder::World does not know it.
        int InheritType = 1;
    };

    // One bone of a skin: its pull on the mesh's vertices, and where it was when they were bound, by default where its
    // node is. A rotation is about one axis.
    struct FbxCluster
    {
        int64_t                      Bone = 0;
        std::vector<int>             Vertices;
        std::vector<float>           Weights;
        std::optional<HM::Matrix4x4> BindToWorld;
    };

    // Linear keys of one of a node's Lcl properties.
    struct FbxKeys
    {
        int64_t                  Node = 0;
        std::string              Property;
        std::vector<double>      Seconds;
        std::vector<HM::Vector3> Values;
    };

    inline HM::Matrix4x4 ToMatrix(const FbxTransform& transform)
    {
        const HM::Vector3& t = transform.Translation;
        const HM::Vector3& s = transform.Scale;
        return HM::Matrix4x4::GetTranslation(t.x(), t.y(), t.z()) *
               HM::Quaternion::FromEuler(transform.RotationDegrees).ToMatrix() *
               HM::Matrix4x4::GetScale(s.x(), s.y(), s.z());
    }

    // Objects are added in order and joined by Connect; 0 is the scene's root.
    class FbxBuilder
    {
    public:
        // Y-up, right-handed and in metres, the engine's space. FBX's default unit is the centimetre,
        // a UnitScaleFactor of 1.
        int    UpAxis        = 1;
        int    FrontAxis     = 2;
        int    FrontAxisSign = 1;
        int    CoordAxisSign = 1;
        double UnitScale     = 100.0;
        // The program that wrote the file, by which ufbx tells Blender's materials.
        std::string Creator = "";

        std::string Objects;
        std::string Connections;
        int64_t     NextId = 1000;
        // Of each node, in the file's own axes and unit.
        std::map<int64_t, HM::Matrix4x4> World = { { 0, HM::Matrix4x4::GetIdentity() } };

        void Connect(int64_t child, int64_t parent)
        {
            Connections += "C: \"OO\"," + std::to_string(child) + "," + std::to_string(parent) + "\n";
        }

        int64_t AddMesh(const FbxMesh& mesh)
        {
            std::vector<float> positions;
            for (const HM::Vector3& position : mesh.Positions)
            {
                positions.insert(positions.end(), { position.x(), position.y(), position.z() });
            }
            // A polygon's last corner is written as its complement.
            std::vector<int> corners;
            for (const std::vector<int>& polygon : mesh.Polygons)
            {
                corners.insert(corners.end(), polygon.begin(), polygon.end());
                corners.back() = ~corners.back();
            }

            const int64_t id = NextId++;
            Objects += "Geometry: " + std::to_string(id) + ", \"Geometry::\", \"Mesh\" {\n" +
                       Array("Vertices", positions) + Array("PolygonVertexIndex", corners) + "GeometryVersion: 124\n";
            std::string layer;
            const auto  addLayer = [&](const char* type, const char* mapping, const char* reference,
                                      const std::string& data)
            {
                Objects += std::string(type) + ": 0 {\nVersion: 101\nName: \"\"\nMappingInformationType: \"" + mapping +
                           "\"\nReferenceInformationType: \"" + reference + "\"\n" + data + "}\n";
                layer += std::string("LayerElement:  {\nType: \"") + type + "\"\nTypedIndex: 0\n}\n";
            };
            if (!mesh.Normals.empty())
            {
                addLayer("LayerElementNormal", "ByPolygonVertex", "Direct", Array("Normals", mesh.Normals));
            }
            if (!mesh.Uvs.empty())
            {
                addLayer("LayerElementUV", "ByPolygonVertex", "Direct", Array("UV", mesh.Uvs));
            }
            if (!mesh.Materials.empty())
            {
                addLayer("LayerElementMaterial", "ByPolygon", "IndexToDirect", Array("Materials", mesh.Materials));
            }
            Objects += "Layer: 0 {\nVersion: 100\n" + layer + "}\n}\n";
            return id;
        }

        int64_t AddNode(const std::string& name, const FbxTransform& transform = {}, int64_t parent = 0)
        {
            const int64_t id = NextId++;
            World[id]        = World[parent] * ToMatrix(transform);
            Objects += "Model: " + std::to_string(id) + ", \"Model::" + name + "\", \"Mesh\" {\nVersion: 232\n" +
                       "Properties70:  {\n" +
                       Property("Lcl Translation", "\"Lcl Translation\", \"\", \"A\"", transform.Translation) +
                       Property("Lcl Rotation", "\"Lcl Rotation\", \"\", \"A\"", transform.RotationDegrees) +
                       Property("Lcl Scaling", "\"Lcl Scaling\", \"\", \"A\"", transform.Scale) +
                       Property("GeometricTranslation", "\"Vector3D\", \"Vector\", \"\"", transform.GeometricTranslation) +
                       Property("GeometricScaling", "\"Vector3D\", \"Vector\", \"\"", transform.GeometricScale) +
                       "P: \"InheritType\", \"enum\", \"\", \"\"," + std::to_string(transform.InheritType) + "\n" +
                       "}\n}\n";
            Connect(id, parent);
            return id;
        }

        // A node drawing mesh, which may be drawn by several.
        int64_t AddMeshNode(const std::string& name, int64_t mesh, const FbxTransform& transform = {},
                            int64_t parent = 0)
        {
            const int64_t node = AddNode(name, transform, parent);
            Connect(mesh, node);
            return node;
        }

        // Binds mesh, drawn by node, to bones, which are nodes added before.
        int64_t AddSkin(int64_t mesh, int64_t node, const std::vector<FbxCluster>& clusters)
        {
            const int64_t skin = NextId++;
            Objects += "Deformer: " + std::to_string(skin) +
                       ", \"Deformer::\", \"Skin\" {\nVersion: 101\nLink_DeformAcuracy: 50\n}\n";
            Connect(skin, mesh);
            for (const FbxCluster& cluster : clusters)
            {
                const HM::Matrix4x4 boneToWorld = cluster.BindToWorld.value_or(World[cluster.Bone]);
                const int64_t       id          = NextId++;
                Objects += "Deformer: " + std::to_string(id) + ", \"SubDeformer::\", \"Cluster\" {\nVersion: 100\n" +
                           Array("Indexes", cluster.Vertices) + Array("Weights", cluster.Weights) +
                           Array("Transform", Elements(boneToWorld.Inverse() * World[node])) +
                           Array("TransformLink", Elements(boneToWorld)) + "}\n";
                Connect(id, skin);
                Connect(cluster.Bone, id);
            }
            return skin;
        }

        // An animation stack of one layer, lasting from begin to end in seconds.
        void AddClip(const std::string& name, double begin, double end, const std::vector<FbxKeys>& channels)
        {
            const int64_t stack = NextId++;
            const int64_t layer = NextId++;
            Objects += "AnimationStack: " + std::to_string(stack) + ", \"AnimStack::" + name +
                       "\", \"\" {\nProperties70:  {\nP: \"LocalStart\", \"KTime\", \"Time\", \"\"," +
                       std::to_string(Ticks(begin)) + "\nP: \"LocalStop\", \"KTime\", \"Time\", \"\"," +
                       std::to_string(Ticks(end)) + "\n}\n}\nAnimationLayer: " + std::to_string(layer) +
                       ", \"AnimLayer::Base\", \"\" {\n}\n";
            Connect(layer, stack);
            for (const FbxKeys& keys : channels)
            {
                const int64_t node = NextId++;
                Objects += "AnimationCurveNode: " + std::to_string(node) + ", \"AnimCurveNode::\", \"\" {\n}\n";
                Connect(node, layer);
                ConnectProperty(node, keys.Node, keys.Property);
                for (size_t axis = 0; axis < 3; ++axis)
                {
                    std::vector<int64_t> times;
                    std::vector<float>   values;
                    for (size_t key = 0; key < keys.Seconds.size(); ++key)
                    {
                        times.push_back(Ticks(keys.Seconds[key]));
                        values.push_back(keys.Values[key][axis]);
                    }
                    const int64_t curve = NextId++;
                    Objects += "AnimationCurve: " + std::to_string(curve) +
                               ", \"AnimCurve::\", \"\" {\nDefault: 0\nKeyVer: 4008\n" + Array("KeyTime", times) +
                               Array("KeyValueFloat", values) + Array("KeyAttrFlags", std::vector<int>{ LINEAR_KEY }) +
                               Array("KeyAttrDataFloat", std::vector<int>{ 0, 0, 0, 0 }) +
                               Array("KeyAttrRefCount", std::vector<size_t>{ times.size() }) + "}\n";
                    ConnectProperty(curve, node, std::string("d|") + "XYZ"[axis]);
                }
            }
        }

        // Joins a node's material slots in the order they are added. properties are the lines of its Properties70 (see
        // Number and Color).
        int64_t AddMaterial(const std::string& name, int64_t node, const std::string& properties = "",
                            const std::string& shadingModel = "phong")
        {
            const int64_t id = NextId++;
            Objects += "Material: " + std::to_string(id) + ", \"Material::" + name +
                       "\", \"\" {\nVersion: 102\nShadingModel: \"" + shadingModel +
                       "\"\nMultiLayer: 0\nProperties70:  {\n" + properties + "}\n}\n";
            Connect(id, node);
            return id;
        }

        // An image connected to each of a material's properties named. embedded is the content of one inside the file.
        int64_t AddTexture(int64_t material, const std::vector<std::string>& properties, const std::string& relative,
                        const std::string& absolute = "", const std::string& embedded = "")
        {
            const int64_t id = NextId++;
            Objects += "Texture: " + std::to_string(id) + ", \"Texture::Image\", \"\" {\nType: \"TextureVideoClip\"\nVersion: 202\n"
                       "FileName: \"" + absolute + "\"\nRelativeFilename: \"" + relative + "\"\n}\n";
            for (const std::string& property : properties)
            {
                ConnectProperty(id, material, property);
            }
            if (!embedded.empty())
            {
                Connect(AddVideo(relative, absolute, embedded), id);
            }
            return id;
        }

        // The content of an image, which the textures it is connected to show.
        int64_t AddVideo(const std::string& relative, const std::string& absolute, const std::string& embedded)
        {
            const int64_t id = NextId++;
            Objects += "Video: " + std::to_string(id) + ", \"Video::Image\", \"Clip\" {\nType: \"Clip\"\nFilename: \"" +
                       absolute + "\"\nRelativeFilename: \"" + relative + "\"\nContent: , \"" + Base64(embedded) +
                       "\"\n}\n";
            return id;
        }

        static std::string Number(const std::string& name, double value)
        {
            std::ostringstream text;
            text << "P: \"" << name << "\", \"double\", \"Number\", \"\"," << value << "\n";
            return text.str();
        }

        static std::string Integer(const std::string& name, int64_t value)
        {
            return "P: \"" + name + "\", \"int\", \"Integer\", \"\"," + std::to_string(value) + "\n";
        }

        static std::string Color(const std::string& name, float r, float g, float b)
        {
            return Property(name.c_str(), "\"Color\", \"\", \"A\"", HM::Vector3(r, g, b));
        }

        std::string Build() const
        {
            const auto setting = [](const char* name, int value)
            { return std::string("P: \"") + name + "\", \"int\", \"Integer\", \"\"," + std::to_string(value) + "\n"; };
            std::ostringstream unit;
            unit << UnitScale;
            return "; FBX 7.4.0 project file\nFBXHeaderExtension:  {\nFBXHeaderVersion: 1003\nFBXVersion: 7400\nCreator: \"" +
                   Creator + "\"\n}\n"
                   "GlobalSettings:  {\nVersion: 1000\nProperties70:  {\n" +
                   setting("UpAxis", UpAxis) + setting("UpAxisSign", 1) + setting("FrontAxis", FrontAxis) +
                   setting("FrontAxisSign", FrontAxisSign) + setting("CoordAxis", 0) +
                   setting("CoordAxisSign", CoordAxisSign) +
                   "P: \"UnitScaleFactor\", \"double\", \"Number\", \"\"," + unit.str() +
                   "\n}\n}\nObjects:  {\n" + Objects + "}\nConnections:  {\n" + Connections + "}\n";
        }

    private:
        static constexpr int LINEAR_KEY = 4;

        // FBX counts time in these.
        static int64_t Ticks(double seconds) { return static_cast<int64_t>(seconds * 46186158000.0); }

        void ConnectProperty(int64_t child, int64_t parent, const std::string& property)
        {
            Connections += "C: \"OP\"," + std::to_string(child) + "," + std::to_string(parent) + ", \"" + property +
                           "\"\n";
        }

        static std::string Base64(const std::string& bytes)
        {
            static constexpr char DIGITS[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::string           text;
            for (size_t i = 0; i < bytes.size(); i += 3)
            {
                uint32_t group = 0;
                for (size_t j = 0; j < 3; ++j)
                {
                    group = group << 8 | (i + j < bytes.size() ? static_cast<unsigned char>(bytes[i + j]) : 0u);
                }
                for (size_t digit = 0; digit < 4; ++digit)
                {
                    text += i + digit <= bytes.size() ? DIGITS[group >> (18 - 6 * digit) & 63] : '=';
                }
            }
            return text;
        }

        static std::vector<float> Elements(const HM::Matrix4x4& matrix)
        {
            std::vector<float> elements;
            for (size_t column = 0; column < 4; ++column)
            {
                for (size_t row = 0; row < 4; ++row)
                {
                    elements.push_back(matrix[column][row]);
                }
            }
            return elements;
        }

        static std::string Property(const char* name, const char* type, const HM::Vector3& value)
        {
            return std::string("P: \"") + name + "\", " + type + "," +
                   Join(std::vector<float>{ value.x(), value.y(), value.z() }) + "\n";
        }
    };

    // The box from (0, 0, 0) to size, its faces counter-clockwise seen from outside.
    inline FbxMesh Box(const HM::Vector3& size)
    {
        FbxMesh mesh;
        for (int corner = 0; corner < 8; ++corner)
        {
            mesh.Positions.push_back(HM::Vector3((corner & 1) != 0 ? size.x() : 0.0f, (corner & 2) != 0 ? size.y() : 0.0f,
                                                 (corner & 4) != 0 ? size.z() : 0.0f));
        }
        mesh.Polygons = { { 4, 5, 7, 6 }, { 0, 2, 3, 1 }, { 1, 3, 7, 5 }, { 0, 4, 6, 2 }, { 2, 6, 7, 3 }, { 0, 1, 5, 4 } };
        return mesh;
    }
}
