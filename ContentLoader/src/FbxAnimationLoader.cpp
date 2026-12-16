#include "FbxAnimationLoader.hpp"

#include "FbxScene.hpp"
#include "FbxSkin.hpp"

#include "Logger/api/Logger.hpp"

#include <algorithm>
#include <memory>

namespace ContentLoader {
namespace {
constexpr double SAMPLE_RATE = 30.0;
// Of the motion of the nodes above the joints: an hour, so a malformed clip
// length costs little.
constexpr double MAX_SAMPLES = SAMPLE_RATE * 3600.0;
// What each of ufbx's two allocators may take to bake one clip.
constexpr size_t BAKE_MEMORY_LIMIT = size_t{512} << 20;

struct BakedAnimDeleter {
  void operator()(ufbx_baked_anim *anim) const { ufbx_free_baked_anim(anim); }
};
using BakedAnim = std::unique_ptr<ufbx_baked_anim, BakedAnimDeleter>;

// A clip's keys by ufbx_node::typed_id; null for a node the clip leaves alone.
using BakedNodes = std::vector<const ufbx_baked_node *>;

// The part of the file's timeline a clip plays, in seconds. The clip's own
// times start at 0.
struct ClipRange {
  double Begin = 0.0;
  double End = 0.0;
};

ufbx_transform TransformAt(const ufbx_node &node, const BakedNodes &baked,
                           double time) {
  const ufbx_baked_node *const keys = baked[node.typed_id];
  if (keys == nullptr) {
    return node.local_transform;
  }
  return {ufbx_evaluate_baked_vec3(keys->translation_keys, time),
          ufbx_evaluate_baked_quat(keys->rotation_keys, time),
          ufbx_evaluate_baked_vec3(keys->scale_keys, time)};
}

bool IsConstant(const ufbx_baked_node &keys) {
  return keys.constant_translation && keys.constant_rotation &&
         keys.constant_scale;
}

// Curves may run past the clip, as when clips share one timeline: what is
// outside counts at its ends.
template <typename Keys>
void AddTimes(const Keys &keys, bool constant, const ClipRange &range,
              std::vector<double> &times) {
  if (constant) {
    times.push_back(range.Begin);
    return;
  }
  for (const auto &key : keys) {
    times.push_back(std::clamp(key.time, range.Begin, range.End));
  }
}

void SortTimes(std::vector<double> &times) {
  std::ranges::sort(times);
  const auto repeated = std::ranges::unique(times);
  times.erase(repeated.begin(), repeated.end());
}

float ToClipTime(double time, const ClipRange &range) {
  return static_cast<float>(time - range.Begin);
}

// A channel that never changes needs one key.
template <typename T> void ReduceConstant(LoadedKeys<T> &keys) {
  if (!keys.Values.empty() &&
      std::ranges::all_of(keys.Values, [&](const T &value) {
        return value == keys.Values.front();
      })) {
    keys.Times.resize(1);
    keys.Values.resize(1);
  }
}

// A joint's keys are its node's own.
void ReadKeys(const ufbx_baked_node &baked, const ClipRange &range,
              LoadedJointChannel &channel) {
  const auto read = [&range](const auto &source, bool constant, auto &keys,
                             const auto &valueAt) {
    std::vector<double> times;
    AddTimes(source, constant, range, times);
    SortTimes(times);
    for (const double time : times) {
      keys.Times.push_back(ToClipTime(time, range));
      keys.Values.push_back(valueAt(source, time));
    }
    ReduceConstant(keys);
  };
  const auto vectorAt = [](const ufbx_baked_vec3_list &keys, double time) {
    return ToVector3(ufbx_evaluate_baked_vec3(keys, time));
  };
  const auto quaternionAt = [](const ufbx_baked_quat_list &keys, double time) {
    return ToQuaternion(ufbx_evaluate_baked_quat(keys, time));
  };
  read(baked.translation_keys, baked.constant_translation, channel.Translation,
       vectorAt);
  read(baked.rotation_keys, baked.constant_rotation, channel.Rotation,
       quaternionAt);
  read(baked.scale_keys, baked.constant_scale, channel.Scale, vectorAt);
}

// A topmost joint's keys hold the nodes above it too, as its bind pose does.
// Those that move are sampled often, since turning one swings the joint along
// an arc.
void ReadTopmostKeys(const ufbx_node &node, const BakedNodes &baked,
                     const ClipRange &range, LoadedJointChannel &channel) {
  std::vector<double> times;
  if (const ufbx_baked_node *const own = baked[node.typed_id]) {
    AddTimes(own->translation_keys, own->constant_translation, range, times);
    AddTimes(own->rotation_keys, own->constant_rotation, range, times);
    AddTimes(own->scale_keys, own->constant_scale, range, times);
  }
  bool movedFromAbove = false;
  for (const ufbx_node *above = node.parent; above != nullptr;
       above = above->parent) {
    if (const ufbx_baked_node *const keys = baked[above->typed_id]) {
      AddTimes(keys->translation_keys, true, range, times);
      movedFromAbove = movedFromAbove || !IsConstant(*keys);
    }
  }
  if (movedFromAbove) {
    const auto samples = static_cast<size_t>(
        std::clamp((range.End - range.Begin) * SAMPLE_RATE, 0.0, MAX_SAMPLES));
    for (size_t i = 0; i <= samples; ++i) {
      times.push_back(std::min(
          range.Begin + static_cast<double>(i) / SAMPLE_RATE, range.End));
    }
    times.push_back(range.End);
  }
  SortTimes(times);

  ufbx_quat previous = ufbx_identity_quat;
  for (const double time : times) {
    const ufbx_transform own = TransformAt(node, baked, time);
    ufbx_matrix matrix = ufbx_transform_to_matrix(&own);
    for (const ufbx_node *above = node.parent; above != nullptr;
         above = above->parent) {
      const ufbx_transform transform = TransformAt(*above, baked, time);
      const ufbx_matrix toParent = ufbx_transform_to_matrix(&transform);
      matrix = ufbx_matrix_mul(&toParent, &matrix);
    }
    ufbx_transform world = ufbx_matrix_to_transform(&matrix);
    world.rotation = ufbx_quat_fix_antipodal(world.rotation, previous);
    previous = world.rotation;

    channel.Translation.Times.push_back(ToClipTime(time, range));
    channel.Translation.Values.push_back(ToVector3(world.translation));
    channel.Rotation.Values.push_back(ToQuaternion(world.rotation));
    channel.Scale.Values.push_back(ToVector3(world.scale));
  }
  channel.Rotation.Times = channel.Translation.Times;
  channel.Scale.Times = channel.Translation.Times;
  ReduceConstant(channel.Translation);
  ReduceConstant(channel.Rotation);
  ReduceConstant(channel.Scale);
}

// Logs and returns nullopt when the stack cannot be baked.
std::optional<LoadedAnimationClip> LoadClip(const ufbx_scene &scene,
                                            const FbxSkeleton &skeleton,
                                            size_t index,
                                            const std::string &path) {
  const ufbx_anim_stack &stack = *scene.anim_stacks.data[index];
  LoadedAnimationClip clip;
  clip.Name = stack.name.length > 0
                  ? std::string(stack.name.data, stack.name.length)
                  : "Animation " + std::to_string(index);

  ufbx_bake_opts options{};
  options.temp_allocator.memory_limit = BAKE_MEMORY_LIMIT;
  options.result_allocator.memory_limit = BAKE_MEMORY_LIMIT;
  options.resample_rate = SAMPLE_RATE;
  options.key_reduction_enabled = true;
  options.key_reduction_rotation = true;
  // Not trim_start_time: ufbx 0.25 then scales the children of a split bone by
  // its scale at another time.
  ufbx_error error{};
  const BakedAnim anim(ufbx_bake_anim(&scene, stack.anim, &options, &error));
  if (!anim) {
    LOGERROR("Animation '", clip.Name, "' of FBX [", path, "] cannot be read: ",
             std::string(error.description.data, error.description.length));
    return std::nullopt;
  }
  // A stack without a range of its own plays from 0 to its last key.
  ClipRange range{anim->playback_time_begin, anim->playback_time_end};
  if (range.Begin >= range.End) {
    range = {0.0, std::max(anim->key_time_max, 0.0)};
  }
  clip.Duration = ToClipTime(range.End, range);

  BakedNodes baked(scene.nodes.count, nullptr);
  for (const ufbx_baked_node &node : anim->nodes) {
    baked[node.typed_id] = &node;
  }
  for (size_t joint = 0; joint < skeleton.Nodes.size(); ++joint) {
    const ufbx_node &node = *skeleton.Nodes[joint];
    LoadedJointChannel channel;
    channel.Joint = static_cast<uint32_t>(joint);
    if (skeleton.Parents[joint] < 0) {
      ReadTopmostKeys(node, baked, range, channel);
    } else if (baked[node.typed_id] != nullptr) {
      ReadKeys(*baked[node.typed_id], range, channel);
    }
    if (!channel.Translation.Times.empty()) {
      clip.Channels.push_back(std::move(channel));
    }
  }
  return clip;
}
} // namespace

std::optional<std::vector<LoadedAnimationClip>>
LoadFbxAnimations(const std::string &path) {
  const FbxScene scene = LoadFbxScene(path);
  if (!scene) {
    return std::nullopt;
  }

  std::vector<LoadedAnimationClip> clips;
  const FbxSkeleton skeleton = FindFbxJoints(*scene);
  if (skeleton.IsEmpty()) {
    if (scene->anim_curves.count > 0) {
      LOGWARNING("FBX [", path,
                 "] has animations but no skinned mesh; no clips are loaded");
    }
    return clips;
  }
  for (size_t index = 0; index < scene->anim_stacks.count; ++index) {
    std::optional<LoadedAnimationClip> clip =
        LoadClip(*scene, skeleton, index, path);
    if (!clip) {
      return std::nullopt;
    }
    clips.push_back(std::move(*clip));
  }
  return clips;
}
} // namespace ContentLoader
