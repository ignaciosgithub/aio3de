# Copyright (c) Contributors to the Open 3D Engine Project.
# For complete copyright and license terms please see the LICENSE at the root of this distribution.
# SPDX-License-Identifier: Apache-2.0 OR MIT

import azlmbr.asset as asset
import azlmbr.bus as bus
import azlmbr.components as components
import azlmbr.editor as editor
import azlmbr.entity as entity
import azlmbr.legacy.general as general
import azlmbr.math as azmath
import azlmbr.physics as physics
import json
import math
import os
import time

pending_lua_entity_references = []
script_component_records = []
level_root_entity_id = None
default_parent_entity_id = None


def component(entity_id, name):
    type_ids = editor.EditorComponentAPIBus(
        bus.Broadcast, "FindComponentTypeIdsByEntityType", [name], entity.EntityType().Game
    )
    if not type_ids:
        raise RuntimeError(f"Missing Editor component type: {name}")
    outcome = editor.EditorComponentAPIBus(bus.Broadcast, "AddComponentsOfType", entity_id, type_ids)
    if not outcome.IsSuccess():
        raise RuntimeError(f"Could not add component {name}: {outcome.GetError()}")
    return outcome.GetValue()[0]


def component_property_path(component_id, names):
    paths = editor.EditorComponentAPIBus(bus.Broadcast, "BuildComponentPropertyList", component_id)
    for name in names:
        suffix = name.lower()
        matches = [path for path in paths if path.lower() == suffix or path.lower().endswith("|" + suffix)]
        if matches:
            return max(matches, key=lambda path: path.count("|"))
    return None


def set_property(component_id, names, value, required=False):
    path = component_property_path(component_id, names)
    if path is None:
        if required:
            raise RuntimeError(f"Could not find component property {names}")
        return False
    outcome = editor.EditorComponentAPIBus(
        bus.Broadcast, "SetComponentProperty", component_id, path, value
    )
    if not outcome.IsSuccess() and required:
        raise RuntimeError(f"Could not set component property {path}: {outcome.GetError()}")
    return outcome.IsSuccess()


def wait_for_script_properties(component_id, script_path, names):
    deadline = time.monotonic() + 10.0
    while time.monotonic() < deadline:
        paths = editor.EditorComponentAPIBus(bus.Broadcast, "BuildComponentPropertyList", component_id)
        found = {name: next((p for p in paths if p.lower().endswith("|" + name.lower())), None) for name in names}
        if all(found.values()):
            return
        general.idle_wait(0.1)
    raise RuntimeError(f"Timed out loading Lua properties for {script_path}: {found}")


def asset_id(paths):
    for path in paths:
        result = asset.AssetCatalogRequestBus(
            bus.Broadcast, "GetAssetIdByPath", path, azmath.Uuid(), False
        )
        if result.is_valid():
            return result
    return None


def make_entity(name, position, scale=1.0, component_names=(), parent=None):
    parent_id = parent if parent is not None else default_parent_entity_id
    if parent_id is None or not parent_id.IsValid():
        raise RuntimeError(f"Could not determine a valid parent for {name}")
    entity_id = editor.ToolsApplicationRequestBus(bus.Broadcast, "CreateNewEntity", parent_id)
    if not entity_id.IsValid():
        raise RuntimeError(f"Could not create entity {name}")
    editor.EditorEntityAPIBus(bus.Event, "SetName", entity_id, name)
    components.TransformBus(
        bus.Event, "SetLocalTranslation", entity_id,
        azmath.Vector3(float(position[0]), float(position[1]), float(position[2]))
    )
    if isinstance(scale, (list, tuple)):
        editor.AddNonUniformScaleComponent(
            entity_id, azmath.Vector3(float(scale[0]), float(scale[1]), float(scale[2]))
        )
    else:
        components.TransformBus(bus.Event, "SetLocalUniformScale", entity_id, float(scale))
    result = {"id": entity_id, "name": name, "components": []}
    for component_name in component_names:
        result["components"].append(component(entity_id, component_name))
    return result


def set_mesh(owner, model_path, material_paths):
    model_id = asset_id([model_path])
    material_id = asset_id(material_paths)
    if model_id is None or material_id is None:
        raise RuntimeError(f"Could not resolve primitive assets for {owner['name']}")
    material_component = component(owner["id"], "Material")
    owner["components"].append(material_component)
    model_set = False
    material_set = False
    for component_id in owner["components"]:
        model_set = set_property(component_id, ["Model Asset", "ModelAsset"], model_id) or model_set
        material_set = set_property(
            component_id,
            ["Material Asset", "Material", "Material Override", "Default Material",
             "MaterialSlots|Slots|0|MaterialAsset", "Material Slots|Slots|0|Material Asset"],
            material_id
        ) or material_set
    if not model_set or not material_set:
        raise RuntimeError(f"Could not assign the primitive model/material to {owner['name']}")


def add_lua(owner, filename, property_names):
    script_component = component(owner["id"], "Lua Script")
    script_path = f"Scripts/ToolsTour/{filename}"
    script_asset = asset_id([
        script_path.lower().replace(".lua", ".luac"),
        script_path,
        script_path.lower(),
    ])
    if script_asset is None:
        raise RuntimeError(f"Could not resolve script asset {script_path}")
    set_property(script_component, ["Script"], script_asset, required=True)
    editor.EditorComponentAPIBus(bus.Broadcast, "DisableComponents", [script_component])
    editor.EditorComponentAPIBus(bus.Broadcast, "EnableComponents", [script_component])
    wait_for_script_properties(script_component, script_path, property_names)
    record = {
        "component_id": script_component,
        "entity_name": owner["name"],
        "asset_hint": script_path.lower().replace(".lua", ".luac"),
        "property_names": property_names,
    }
    script_component_records.append(record)
    return record


def set_lua_property(record, name, value):
    component_id = record["component_id"]
    path = component_property_path(component_id, [name])
    if path is None:
        raise RuntimeError(f"Could not find Lua property {name}")
    outcome = editor.EditorComponentAPIBus(
        bus.Broadcast, "SetComponentProperty", component_id, path, value
    )
    if not outcome.IsSuccess():
        raise RuntimeError(f"Could not set Lua property {name}: {outcome.GetError()}")


def set_lua_entity_reference(record, property_name, target):
    pending_lua_entity_references.append({
        "source_entity": record["entity_name"],
        "script_asset": record["asset_hint"],
        "property_name": property_name,
        "target_entity": target["name"],
    })


def postprocess_lua_entity_references():
    prefab_path = os.path.abspath(
        os.path.join(os.path.dirname(__file__), "..", "..", "Levels", "ToolsTour", "ToolsTour.prefab")
    )
    with open(prefab_path, "r", encoding="utf-8") as prefab_file:
        prefab = json.load(prefab_file)
    entities_by_name = {
        item.get("Name"): item for item in prefab.get("Entities", {}).values() if item.get("Name")
    }
    container_id = prefab.get("ContainerEntity", {}).get("Id")
    if not container_id:
        raise RuntimeError("Could not find the ToolsTour prefab container entity")
    for entity_name, entity_data in entities_by_name.items():
        for component_data in entity_data.get("Components", {}).values():
            if "TransformComponent" not in component_data.get("$type", ""):
                continue
            if "Parent Entity" not in component_data:
                raise RuntimeError(f"{entity_name} has no serialized Transform parent")
            if not component_data["Parent Entity"]:
                component_data["Parent Entity"] = container_id
    for record in script_component_records:
        owner = entities_by_name.get(record["entity_name"])
        matches = [] if owner is None else [
            item for item in owner.get("Components", {}).values()
            if item.get("$type") == "ScriptEditorComponent"
            and item.get("ScriptAsset", {}).get("assetHint", "").lower() == record["asset_hint"]
        ]
        if len(matches) != 1:
            raise RuntimeError(f"Could not find serialized Lua script on {record['entity_name']}")
        properties = matches[0].get("ScriptComponent", {}).get("Properties", {}).get("Properties", [])
        names = {prop.get("name") for prop in properties}
        missing = [name for name in record["property_names"] if name not in names]
        if missing:
            raise RuntimeError(f"Lua properties were not serialized on {record['entity_name']}: {missing}")

    for reference in pending_lua_entity_references:
        target = entities_by_name.get(reference["target_entity"])
        owner = entities_by_name.get(reference["source_entity"])
        if target is None or owner is None:
            raise RuntimeError(f"Missing serialized entity for {reference}")
        script = next(
            item for item in owner.get("Components", {}).values()
            if item.get("$type") == "ScriptEditorComponent"
            and item.get("ScriptAsset", {}).get("assetHint", "").lower() == reference["script_asset"]
        )
        properties = script["ScriptComponent"]["Properties"]["Properties"]
        entry = next(
            (prop for prop in properties if prop.get("name") == reference["property_name"]), None
        )
        if entry is None:
            raise RuntimeError(f"Missing serialized Lua reference {reference['property_name']}")
        value = entry.get("value")
        if not isinstance(value, dict) or value.get("$type") not in ("EntityId", "AZ::EntityId"):
            raise RuntimeError(f"Unexpected serialized entity reference in {reference}")
        value["value"] = target["Id"]

    temporary_path = prefab_path + ".tmp"
    with open(temporary_path, "w", encoding="utf-8") as prefab_file:
        json.dump(prefab, prefab_file, indent=4)
        prefab_file.write("\n")
    os.replace(temporary_path, prefab_path)


def save_level_and_wait_for_file():
    prefab_path = os.path.abspath(
        os.path.join(os.path.dirname(__file__), "..", "..", "Levels", "ToolsTour", "ToolsTour.prefab")
    )
    previous_mtime = os.stat(prefab_path).st_mtime_ns if os.path.exists(prefab_path) else 0
    if not general.save_level():
        raise RuntimeError(f"Editor failed to save ToolsTour at {prefab_path}")
    deadline = time.monotonic() + 15.0
    while time.monotonic() < deadline:
        general.idle_wait(0.1)
        if os.path.exists(prefab_path) and os.stat(prefab_path).st_mtime_ns > previous_mtime:
            return
    raise RuntimeError(f"Timed out waiting for ToolsTour prefab at {prefab_path}")


def wire_video_screen_material():
    prefab_path = os.path.abspath(
        os.path.join(os.path.dirname(__file__), "..", "..", "Levels", "ToolsTour", "ToolsTour.prefab")
    )
    with open(prefab_path, "r", encoding="utf-8") as prefab_file:
        prefab = json.load(prefab_file)

    video_screen = next(
        entity_data
        for entity_data in prefab["Entities"].values()
        if entity_data.get("Name") == "Tour Video Screen"
    )
    components = video_screen["Components"]
    target_guid = components["EditorVideoTextureComponent"]["Config"]["TargetTexture"]["assetId"]["guid"]
    material_config = components["EditorMaterialComponent"]["Controller"]["Configuration"]
    materials = material_config["materials"]
    assignments = materials.values() if isinstance(materials, dict) else (
        material["Value"] for material in materials
    )
    for assignment in assignments:
        if "MaterialAsset" in assignment:
            assignment.setdefault("PropertyOverrides", {})["baseColor.textureMap"] = {
                "$type": "AssetId",
                "Value": {"guid": target_guid},
            }
            break
    else:
        raise RuntimeError("Could not find a material assignment on Tour Video Screen")

    with open(prefab_path, "w", encoding="utf-8") as prefab_file:
        json.dump(prefab, prefab_file, indent=4)
        prefab_file.write("\n")


def add_primitive(owner, model, material, physics=False):
    set_mesh(owner, model, material)
    if physics:
        for name in ("PhysX Static Rigid Body", "PhysX Primitive Collider"):
            owner["components"].append(component(owner["id"], name))


def main():
    global default_parent_entity_id, level_root_entity_id
    general.idle_enable(True)
    create_result = general.create_level_no_prompt("DefaultLevel", "ToolsTour", 1024, 1, 4096, False)
    if create_result == 1:
        raise RuntimeError(
            "ToolsTour already exists; delete Levels/ToolsTour (including _savebackup) before regeneration"
        )
    if create_result != 0:
        raise RuntimeError(f"Could not create ToolsTour level: {create_result}")
    if not general.open_level_no_prompt("ToolsTour"):
        raise RuntimeError("Could not open ToolsTour")
    general.idle_wait_frames(60)
    level_root_entity_id = editor.ToolsApplicationRequestBus(bus.Broadcast, "GetCurrentLevelEntityId")
    if not level_root_entity_id.IsValid():
        raise RuntimeError("Could not get the ToolsTour level root entity")

    geometry = make_entity("ToolsTour Geometry", (0, 0, 0), parent=level_root_entity_id)
    gameplay = make_entity("Tour World Partition", (0, 0, 0), parent=level_root_entity_id)
    default_parent_entity_id = geometry["id"]

    box_model = "objects/_primitives/_box_1x1.fbx.azmodel"
    box_material = [
        "objects/_primitives/_box_1x1_middlegrey.azmaterial",
        "objects/_primitives/_box_1x1_middlegrey.material",
    ]
    sphere_model = "objects/_primitives/_sphere_1x1.fbx.azmodel"
    sphere_material = [
        "objects/_primitives/_sphere_1x1_middlegrey.azmaterial",
        "objects/_primitives/_sphere_1x1_middlegrey.material",
    ]

    floor = make_entity("Tour Floor", (160, 160, -1), (500, 500, 2),
                        ["Mesh", "PhysX Static Rigid Body", "PhysX Primitive Collider"])
    set_mesh(floor, box_model, box_material)

    stations = [
        "Behavior Tree", "VoxelNav", "AI Model Builder", "Neural Bots",
        "World Partition", "C# Scripting", "Soft Body", "Fluid & Wind",
        "Replay", "Video Texture", "Scene View", "AI Assistant",
    ]
    station_roots = []
    for index, tool in enumerate(stations):
        angle = 2.0 * 3.141592653589793 * index / len(stations)
        x = 96.0 + 48.0 * math.cos(angle)
        y = 96.0 + 48.0 * math.sin(angle)
        name = f"Station {index + 1:02d} - {tool}"
        root = make_entity(name, (x, y, 0), parent=geometry["id"])
        station_roots.append(root)
        pad = make_entity(f"{name} Pad", (0, 0, -0.35), (12, 12, 0.7),
                          ["Mesh", "PhysX Static Rigid Body", "PhysX Primitive Collider"],
                          parent=root["id"])
        set_mesh(pad, box_model, box_material)
        post = make_entity(f"{name} Marker Post", (0, 0, 2.0), (0.25, 0.25, 4.0),
                           ["Mesh"], parent=root["id"])
        set_mesh(post, box_model, box_material)

    world_partition = component(gameplay["id"], "World Partition")
    set_property(world_partition, ["Cell size"], 64.0)
    set_property(world_partition, ["Load radius"], 128.0)
    set_property(world_partition, ["Unload radius"], 160.0)
    world_partition_policy = component(geometry["id"], "World Partition Policy")
    set_property(world_partition_policy, ["Policy"], 1, required=True)
    sun = make_entity("Sun", (0, 0, 0), component_names=["Directional Light"],
                      parent=gameplay["id"])
    components.TransformBus(bus.Event, "SetLocalRotation", sun["id"],
                            azmath.Vector3(-0.8726646, 0.0, 0.5235988))
    set_property(sun["components"][0], ["Enable Shadow"], True)
    skybox = asset_id(["lightingpresets/highcontrast/goegap_4k_skyboxcm.exr.streamingimage"])
    diffuse = asset_id(["lightingpresets/highcontrast/goegap_4k_iblglobalcm_ibldiffuse.exr.streamingimage"])
    sky = make_entity("Sky", (0, 0, 0), component_names=["HDRi Skybox", "Global Skylight (IBL)"],
                      parent=gameplay["id"])
    if skybox and diffuse:
        set_property(sky["components"][0], ["Cubemap Texture", "CubemapAsset"], skybox, required=True)
        set_property(sky["components"][1], ["Diffuse Image", "diffuseImageAsset"], diffuse, required=True)

    player = make_entity("Tour Fly Camera", (96, 96, 2.0),
                         component_names=["Input", "Camera", "World Partition Streaming Source"],
                         parent=gameplay["id"])
    input_bindings = asset_id(["InputBindings/ToolsTour.inputbindings",
                               "inputbindings/toolstour.inputbindings"])
    if input_bindings is None:
        raise RuntimeError("Could not resolve InputBindings/ToolsTour.inputbindings")
    set_property(player["components"][0], ["Input to event bindings"], input_bindings, required=True)
    add_lua(player, "FlyCamera.lua", ["MoveSpeed", "FastMoveSpeed", "LookSensitivity"])

    nav_volume = make_entity("Tour Voxel Nav Volume", (96, 96, 5),
                             component_names=["Voxel Nav Volume"], parent=gameplay["id"])
    set_property(nav_volume["components"][0], ["Size", "Settings|Size", "Settings|m_size"],
                 azmath.Vector3(110.0, 110.0, 20.0), required=True)
    set_property(nav_volume["components"][0],
                 ["Voxel Size", "Settings|Voxel size", "Settings|m_voxelSize"], 0.5, required=True)
    set_property(nav_volume["components"][0], ["Debug draw"], 3)
    set_property(nav_volume["components"][0], ["Debug draw paths"], True)

    for index, (x, y, scale) in enumerate([
        (132, 118, (2, 8, 3)), (136, 114, (2, 8, 3)), (140, 118, (2, 8, 3)),
        (132, 126, (2, 8, 3)), (140, 126, (2, 8, 3)), (136, 130, (8, 2, 3)),
    ], 1):
        obstacle = make_entity(
            f"VoxelNav Maze Box {index}", (x, y, scale[2] / 2.0), scale,
            ["Mesh", "PhysX Static Rigid Body", "PhysX Primitive Collider"],
            parent=geometry["id"]
        )
        set_mesh(obstacle, box_model, box_material)

    guard = make_entity("Tour Guard", (144, 96, 1.0),
                        component_names=["Mesh", "Behavior Tree"], parent=gameplay["id"])
    set_mesh(guard, box_model, box_material)
    tree_asset = asset_id(["Trees/TourPatrol.behaviortree.json"])
    if tree_asset is None:
        raise RuntimeError("Could not resolve Trees/TourPatrol.behaviortree.json")
    set_property(guard["components"][1], ["Tree file", "TreeFile", "Tree asset"],
                 "Trees/TourPatrol.behaviortree.json",
                 required=True)
    senses = add_lua(guard, "TourGuardSenses.lua", ["CameraEntity", "SightRange"])
    set_lua_entity_reference(senses, "CameraEntity", player)

    waypoint_a_position = (134, 116, 1.0)
    waypoint_b_position = (142, 124, 1.0)
    waypoint_a = make_entity("VoxelNav Waypoint A", waypoint_a_position, 0.3, ["Mesh"],
                             parent=gameplay["id"])
    waypoint_b = make_entity("VoxelNav Waypoint B", waypoint_b_position, 0.3, ["Mesh"],
                             parent=gameplay["id"])
    set_mesh(waypoint_a, sphere_model, sphere_material)
    set_mesh(waypoint_b, sphere_model, sphere_material)
    components.TransformBus(bus.Event, "SetLocalTranslation", waypoint_a["id"],
                            azmath.Vector3(float(waypoint_a_position[0]),
                                           float(waypoint_a_position[1]),
                                           float(waypoint_a_position[2])))
    components.TransformBus(bus.Event, "SetLocalTranslation", waypoint_b["id"],
                            azmath.Vector3(float(waypoint_b_position[0]),
                                           float(waypoint_b_position[1]),
                                           float(waypoint_b_position[2])))
    for index, position in enumerate([(138, 120, 1.0), (140, 122, 1.0)], 1):
        agent = make_entity(f"VoxelNav Agent {index}", position, 1.5, ["Mesh"], parent=gameplay["id"])
        set_mesh(agent, sphere_model, sphere_material)
        follower = add_lua(agent, "PathFollower.lua", ["WaypointA", "WaypointB", "Speed",
                                                       "RepathInterval", "ArriveDistance"])
        set_lua_entity_reference(follower, "WaypointA", waypoint_a)
        set_lua_entity_reference(follower, "WaypointB", waypoint_b)

    bot = make_entity("Tour Neural Bot", (96, 140, 1.0),
                      component_names=["PhysX Character Controller", "Mesh", "Bot Agent"],
                      parent=gameplay["id"])
    set_mesh(bot, box_model, box_material)
    target = make_entity("Neural Bot Target Dummy", (108, 140, 1.0), 1.5,
                         ["Mesh"], parent=gameplay["id"])
    set_mesh(target, sphere_model, sphere_material)
    set_property(bot["components"][2], ["Target entity", "TargetEntity"], target["id"])

    csharp_spinner = make_entity("Tour C# Spinner", (54, 120, 2.0),
                                 component_names=["Mesh", "C# Script"], parent=gameplay["id"])
    set_mesh(csharp_spinner, box_model, box_material)
    set_property(csharp_spinner["components"][1], ["Class name", "ClassName"],
                 "ToolsTour.TourSpinner", required=True)

    soft_body = make_entity("Tour Soft Body", (48, 96, 7.0), 2.0,
                            ["Mesh", "Soft Body"], parent=gameplay["id"])
    set_mesh(soft_body, sphere_model, sphere_material)

    fluid = make_entity("Tour Fluid Pool", (54, 72, 1.0),
                        component_names=["Mesh", "Fluid Volume"], parent=gameplay["id"])
    set_mesh(fluid, box_model, box_material)
    set_property(fluid["components"][1], ["Affected by wind"], True)
    set_property(fluid["components"][1], ["Parallel solve"], False, required=True)
    set_property(fluid["components"][1], ["Spawn half extents"], azmath.Vector3(3.0, 3.0, 2.0))
    set_property(fluid["components"][1], ["Container half extents"], azmath.Vector3(4.0, 4.0, 3.0))
    wind = make_entity("Tour Wind", (54, 72, 4.0), component_names=["Wind"], parent=gameplay["id"])
    set_property(wind["components"][0], ["Direction"], azmath.Vector3(1.0, 0.0, 0.0))
    set_property(wind["components"][0], ["Speed"], 8.0)
    for index, position in enumerate(((51, 72, 5), (54, 72, 6), (57, 72, 7)), 1):
        wind_box = make_entity(
            f"Tour Wind Box {index}", position, 0.6,
            ["Mesh", "PhysX Dynamic Rigid Body", "PhysX Primitive Collider"],
            parent=gameplay["id"]
        )
        set_mesh(wind_box, box_model, box_material)
    ramp_center = (72.0, 54.0, 2.0)
    ramp_angle = math.radians(17.0)
    replay_ramp = make_entity("Tour Replay Ramp", ramp_center, (12, 4, 1),
                              ["Mesh"], parent=gameplay["id"])
    set_mesh(replay_ramp, box_model, box_material)
    components.TransformBus(bus.Event, "SetLocalRotation", replay_ramp["id"],
                            azmath.Vector3(0.0, ramp_angle, 0.0))
    replay_ramp["components"].append(component(replay_ramp["id"], "PhysX Static Rigid Body"))
    replay_ramp["components"].append(component(replay_ramp["id"], "PhysX Primitive Collider"))
    sphere_radius = 0.5
    ramp_high_end_x = -4.5
    ramp_top_plus_ball_radius = 0.5 + sphere_radius
    ball_lane_offsets = (-1.0, 0.0, 1.0)
    for index, lane_offset in enumerate(ball_lane_offsets, 1):
        ball_position = (
            ramp_center[0] + ramp_high_end_x * math.cos(ramp_angle) +
            ramp_top_plus_ball_radius * math.sin(ramp_angle),
            ramp_center[1] + lane_offset,
            ramp_center[2] - ramp_high_end_x * math.sin(ramp_angle) +
            ramp_top_plus_ball_radius * math.cos(ramp_angle),
        )
        ball = make_entity(
            f"Tour Replay Ball {index}", ball_position,
            component_names=["Mesh", "PhysX Dynamic Rigid Body", "PhysX Primitive Collider",
                             "Replay Tracker"],
            parent=gameplay["id"]
        )
        set_mesh(ball, sphere_model, sphere_material)
        set_property(ball["components"][2], ["Shape Configuration|Shape"],
                     physics.ShapeType_Sphere, required=True)
        set_property(ball["components"][2], ["Shape Configuration|Sphere|Radius"],
                     sphere_radius, required=True)
        set_property(ball["components"][3], ["Track name"], f"TourBall{index}")

    video_entity = make_entity("Tour Video Screen", (96, 48, 2.0), (8, 0.5, 4.5),
                               ["Mesh", "Video Texture"], parent=gameplay["id"])
    set_mesh(video_entity, box_model, box_material)
    video_component = video_entity["components"][1]
    video_asset = asset_id(["Videos/tour.mpg.videotexture"])
    target_asset = asset_id(["Assets/ToolsTour/VideoTextureTarget.attimage"])
    if video_asset is None:
        raise RuntimeError("Could not resolve VideoAsset product Videos/tour.mpg.videotexture")
    if target_asset is None:
        raise RuntimeError("Could not resolve Assets/ToolsTour/VideoTextureTarget.attimage")
    set_property(video_component, ["Video"], video_asset, required=True)
    set_property(video_component, ["Target texture", "TargetTexture"], target_asset, required=True)
    set_property(video_component, ["Play on start"], True, required=True)
    set_property(video_component, ["Loop"], True, required=True)

    prop_index = 0
    for x in (160, 224, 288):
        for y in (160, 224, 288):
            prop_index += 1
            prop = make_entity(f"World Partition Prop {prop_index}", (x, y, 1), 2.0,
                               ["Mesh"], parent=level_root_entity_id)
            set_mesh(prop, box_model, box_material)

    save_level_and_wait_for_file()
    postprocess_lua_entity_references()
    wire_video_screen_material()
    print(f"Generated Tools Tour: {len(stations)} station roots")


try:
    main()
except Exception as error:
    print(f"Tools Tour generation failed: {error}")
    raise
finally:
    general.exit_no_prompt()
