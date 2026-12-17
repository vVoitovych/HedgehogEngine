#version 450

// The depth of a Cutoff material's rigid instance, passing its UVs on to Cutoff.frag.

layout(set = 0, binding = 0) uniform UniformBufferObject
{
    mat4 viewProj;
} ubo;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec2 inTexCoord;

layout(location = 0) out vec2 fragTexCoord;

layout(push_constant) uniform constants
{
    mat4 model;
} PushConstants;

// Forward tests less_or_equal against this depth: the same expressions as GraphForward/Base.vert, and
// invariant in both, so both passes round alike.
invariant gl_Position;

void main()
{
    const vec4 worldPosition = PushConstants.model * vec4(inPosition, 1.0f);
    fragTexCoord = inTexCoord;
    gl_Position  = ubo.viewProj * worldPosition;
}
