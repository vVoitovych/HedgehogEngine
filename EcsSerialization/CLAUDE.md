# EcsSerialization (DLL, namespaces `EcsSerialization`, `Reflection`)

Scene, snapshot, subtree, prefab and save-game serialization over the ECS, plus the component type registry and asset
dependency collection. It knows no engine type: the engine registers its components into it.

## Component types (`api/ComponentTypeRegistry.hpp`)

The one list of component types, names only (no editor types), shared by engine and editor.
`RegisterReflected<T>(ComponentDesc)` (T has `GetProperties()`), `RegisterCustom<T>(desc, registerSerializer, ...)`
(must add a handler of the key) and `RegisterUnserialized<T>` register T in the ECS and its handler in the
`ComponentSerializerRegistry`. `ComponentDesc`: `Key` (the YAML key), `DisplayName`, `Category`, `SortOrder`, `Icon`,
`Addable`, `Removable`, `Inspectable`, `EnabledProperty` (a reflected bool), `AddDefault`. `GetInfos()` is
registration order (= the order serializers write); `GetInfosInOrder()` sorts by `SortOrder` (menus, inspector).
A bad registration (empty, reserved or duplicate key, a type already in the ECS, a non-bool enabled property, a
custom serializer adding no handler) is one `[Components]` error and registers nothing.

Reserved entity keys (`IsReservedEntityKey`): `Entity`, `Name`, `Parent`, `Children`, `Prefab`, `Entities`,
`Overrides`, `PrefabOrigin`. Any other key with no handler is an unknown component: its data is dropped with one
warning per key per document.

## Documents

- `EcsSerializer`: `SerializeToString` writes `Version` first, then `Scene name`, `Scene`. Components write to an
  emitter, so **text is the source of truth** (`SerializeToNode` parses the text). No `Version` means 1. A newer
  version than `FORMAT_VERSION` (2) or a bad `Version` is refused before the ECS is touched. A document is written as
  version 1 byte for byte unless it holds a prefab instance (then 2).
- Subtrees: `SerializeSubtree` writes `Version`, `SourceIds`, `Subtree` with dense local ids in depth-first order
  (root 0). `InstantiateSubtree(registry, ecs, doc, parent, sourceName, InstantiateOptions)` creates a fresh entity
  per local id and remaps entity references through each handler's `RemapEntities`: an id inside the subtree becomes
  its copy, one outside is kept while alive (`ExternalReferences::Keep`) or cleared (`Clear`, prefabs), a dead one
  becomes `INVALID_ENTITY`. Any failure creates nothing. Entity references are `TypeTag::Entity` properties flagged
  `PropertyFlags::EntityRef`.
- Prefab files (`api/Prefab/PrefabDocument.hpp`): `.prefab` = `Version: 1` then `Root` (a subtree document).
- Prefab instances in scenes go through an `IPrefabProvider` (the engine's `PrefabManager`): an instance root is
  written as its path, its entities' ids, its `Overrides` and only the entities added under it. Loading takes two
  passes (reserve every id, then instantiate each prefab over them), so ids survive save, load, Play and Stop, prefab
  edits reach every instance, and overrides survive. A prefab that does not read loads as an empty game object.
- Nested prefabs: `ExpandPrefab` flattens references recursively into one document (`PrefabOrigin` on nested
  entities); a cycle is an error naming the chain. Overrides (`api/Prefab/OverrideSet.hpp`) are per top-level property;
  `ValuesEqual` compares numbers as floats so hand-written YAML matches emitted floats. Removing a component the prefab
  has is not an override (warned, not saved).
- Save games (`api/SaveGame/`): two YAML documents, `Metadata` then `Sections` (`World`, `Scripts`, `GameState`, ...,
  in name order). `ReadSaveGameMetadata` parses only the header, so listing never parses a world. `SaveSlotStore`
  writes `<slot>.tmp` then renames, so a failed write leaves the old save; slot names are 1-64 of `A-Za-z0-9_-`, and
  any other is refused by every call. `SaveMigrationRegistry` runs C++ steps version by version, stopping at the first
  failure.
- Asset dependencies (`api/Assets/AssetDependencyCollector.hpp`, for the Cooker): `PropertyFlags::AssetRef` marks a
  string property naming an asset. The collector knows no asset type: component readers and per-extension followers
  are registered (by the engine). It walks every reference once, so cycles end; missing files are warnings.

The YAML node functions' headers forward-declare `YAML::Node`; callers include yaml-cpp themselves.

## Tests

`EcsSerializationTest`, mostly with a temp `assets://` and an in-memory `IPrefabProvider`. Round trips are compared
byte for byte.
