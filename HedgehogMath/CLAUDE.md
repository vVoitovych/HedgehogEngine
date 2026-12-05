# HedgehogMath (DLL, namespace `HM`)

Vectors, matrices, AABB/OBB/Plane/Frustum, and `Quaternion`.

- `Matrix4x4` stores columns and multiplies column vectors. `Matrix4x4::Ortho` maps depth to [-1, 1]; Vulkan clips
  to [0, 1], so renderer code that needs Vulkan depth builds its own projection.
- `Quaternion`: identity, axis-angle and Euler (degrees), multiply, rotate, normalize, inverse, `Slerp`, `ToMatrix`,
  `LookRotation` (local -Z to forward, +Y up). `FromEuler(e).ToMatrix()` equals TransformSystem's
  `GetRotationX * GetRotationY * GetRotationZ`, which is why `TransformComponent` keeps Euler degrees.
  `ToEuler` gives y in [-90, 90], and z = 0 at gimbal lock.
- `HM::Vector3` has begin/end/size; sol2 would treat it as a container, so `Sol.hpp` opts it out.

Tests: `HedgehogMathTest/` at the repository root (not under this folder), with `NearlyEqual` helpers in
`test_common.hpp`.
