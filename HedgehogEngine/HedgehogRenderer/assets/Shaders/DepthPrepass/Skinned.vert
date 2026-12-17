#version 450

#define PALETTE_SET 1
#include "../Common/Skinning.glsl"

layout(set = 0, binding = 0) uniform UniformBufferObject
{
    mat4 viewProj;
} ubo;

layout(location = 0) in vec3  inPosition;
layout(location = 1) in uvec4 inJoints;
layout(location = 2) in vec4  inWeights;

layout(push_constant) uniform constants
{
    mat4 model;
    uint paletteOffset;
} PushConstants;

// Forward tests less_or_equal against this depth: the same expressions as GraphForward/Skinned.vert, and
// invariant in both, so both passes round alike.
invariant gl_Position;

void main()
{
    const mat4 skinnedModel  = PushConstants.model * SkinMatrix(inJoints, inWeights, PushConstants.paletteOffset);
    const vec4 worldPosition = skinnedModel * vec4(inPosition, 1.0f);
    gl_Position = ubo.viewProj * worldPosition;
}
