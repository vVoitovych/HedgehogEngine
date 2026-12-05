# HedgehogAnimation (static lib, namespace `HedgehogAnimation`)

Skeletal animation as plain data and free functions; no ECS, no renderer. The engine's `AnimationSystem` drives it.
Links yaml-cpp (controller files); ContentLoader's structs are used header-only.

- `Skeleton` (joint names, parents ordered **parent before child**, inverse bind, bind pose) and `AnimationClip` built
  by `BuildSkeleton`/`BuildAnimationClip` from ContentLoader.
- `api/Pose.hpp`: `SamplePose` (a time on a key gives that key exactly; Linear lerps/slerps, Step holds; loop wraps,
  else clamps), `BlendPoses` (weights 0 and 1 copy exactly; rotations nlerp the short way), `ComputeModelPose`,
  `ComputeSkinningPalette` (bind pose gives identities). Everything writes into caller-owned vectors, so steady-state
  evaluation **allocates nothing**; keep it that way (tested with a counting `operator new`).
- `api/BlendStack.hpp`: up to `MAX_BLEND_ENTRIES` (4) entries, oldest first, the newest fading in. A switch mid-fade
  keeps the unfinished blend fading out, so a pose never jumps; a full stack drops the oldest. Entries are clips or
  blend trees (`PushBlendTree`, `SetEntryWeights`; a tree's `Time` is normalized over its weighted cycle).
- Animator controllers: `api/AnimatorController.hpp` (parameters, states, transitions, Any State, exit times, blend
  trees) and `api/AnimatorControllerFile.hpp`, the `.animctrl` YAML. The reader is strict (every mistake one message
  naming it) and the writer round-trips byte for byte. `ValidateAnimatorController(controller, clipNames?)` lists every
  problem by name.
- `api/StateMachine.hpp`: chooses states only (playing clips is the caller's). At most one transition per step; Any
  State transitions first; a trigger is unset only by the transition that tested it.
- `api/BlendTree.hpp`: 1D thresholds or 2D freeform cartesian; weights sum to 1.
- `api/TwoBoneIk.hpp`: law-of-cosines two-bone IK in model space with an optional pole; allocates nothing.
- `api/RootMotion.hpp`: extract, accumulate and remove root motion (default mask: horizontal translation and yaw
  about glTF's +Y).

Tests: `AnimationTest` (`tests/`), on small synthetic skeletons; the no-allocation test covers pose, blend stack,
trees, IK and root motion.
