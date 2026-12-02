# Tools Tour

In Project Manager, choose **New Project → Tools Tour → Create → Build → Open**.
Open `Levels/ToolsTour/ToolsTour` in the Editor, then press **Ctrl+G**. Fly
between the stations to see the included samples.

```sh
scripts/o3de.sh create-project --template-name ToolsTourProject --project-path <project>
cmake -B <project>/build/linux -S <project> -G "Ninja Multi-Config"
cmake --build <project>/build/linux --config profile --target <ProjectName>.GameLauncher
```

| Control | Action |
| --- | --- |
| W / S | Forward / backward |
| A / D | Strafe left / right |
| Mouse | Look |
| Q / E | Fly down / up |
| Shift | Fly faster |

The project contains a C++ game gem (`${Name}`), a generated Tools Tour level,
and small samples for the built-in tools. Regenerate the level from the Editor:

For GPU timing and CSV capture, see the [GPU profiler overlay documentation](../../../docs/aio3de/MANUAL.md#610-gpu-profiler-overlay-and-csv-capture).

```sh
Editor --project-path <project> --runpython Editor/Scripts/build_tools_tour_level.py
```

Regenerate the deterministic AI dataset with
`python Editor/Scripts/make_tour_dataset.py`.

## Stations

### 01 — Behavior Tree

Behavior trees sequence and select actions for an agent. The sample is
`Trees/TourPatrol.behaviortree.json`; the guard patrols three points, waits, and
reactively chases the fly camera when it comes within range. `MoveTo` uses the
VoxelNav volume.

1. Select **Tour Guard** and inspect its **Behavior Tree** component.
2. Open **Tools → Behavior Tree Editor** and load `Trees/TourPatrol.behaviortree.json`.
3. Change one `Wait` node from `1.0` to `2.0` seconds and save.
4. Press **Ctrl+G**; watch the guard pause longer at that patrol point.
5. Fly close to the guard to trigger its chase branch, then fly away to resume patrol.

### 02 — VoxelNav

VoxelNav builds a walkable volume and returns paths around obstacles. The level
includes a box maze and two agents using the project copy of
`Scripts/ToolsTour/PathFollower.lua`.

1. Select **Tour Voxel Nav Volume** and inspect **Voxel Nav Volume**.
2. In the volume component, enable its **Debug draw** and **Debug draw paths**
   settings to visualize the bake and paths in the viewport.
3. Press **Ctrl+G** and watch both agents loop between their two endpoints.
4. Move a maze block and call `VoxelNavRequestBus.Broadcast.Rebuild()` from
   Lua to rebake the volume and see the path change.

### 03 — AI Model Builder

AIBackbone provides the **Tools → AI Model Builder** panel and an API for
recording JSONL datasets. `AIModels/tour_steering.model.json` is an
AIBackbone model specification; `AIModels/tour_steering.jsonl` contains 2,000
fixed-seed examples of a steering mapping.

1. Open **Tools → AI Model Builder**. If prompted, install the optional
   PyTorch/ONNX libraries using the panel's install action.
2. Load `AIModels/tour_steering.model.json` and
   `AIModels/tour_steering.jsonl`.
3. Start training and inspect the live loss value. Training writes
   `AIModels/tour_steering.weights.json` beside the model spec.
4. Export the finished model to ONNX.

### 04 — Neural Bots

The **Bot Agent** component drives a bot with either an imported policy or its
built-in heuristic. Its target is the nearby dummy.

1. Select **Tour Neural Bot** and inspect **Add Component → AI → Bot Agent**.
2. Train the model in station 03; training writes
   `AIModels/tour_steering.weights.json`.
3. Set **Model file** to `AIModels/tour_steering.weights.json`.
4. Press **Ctrl+G** to run the bot with the trained policy.

Input order: target-local XYZ, distance/50, line of sight, own speed/10, facing
cosine, time since seen/2. Outputs: local strafe, local forward, turn, shoot,
jump (zero in this dataset; the current Bot Agent ignores this fifth action).

### 05 — World Partition

The sample uses a 3×3 World Partition grid with the gem's default **64 m** cell
size. The fly camera is a streaming source; nine far-side props occupy cells
2–4 on both grid axes, northeast of the tour.

1. Select **Tour World Partition** and inspect **Add Component → World →
   World Partition** and its generated cells.
2. Select **Tour Fly Camera** and confirm **World Partition Streaming Source**.
3. Press **Ctrl+G**, open the console, and run `wp_stats` to print loaded-cell
   and spawned-entity counts.
4. Fly northeast toward the props to load their cells, then return to watch
   those cells unload. `wp_enabled 0` disables streaming; `wp_enabled 1` enables it again.
5. The gem has a stats command and enable cvar, but no dedicated viewport
   overlay; inspect the generated cell data in the Editor.

### 06 — C# Scripting

`Scripts/ToolsTour/TourSpinner.cs` is a .NET 8 script that spins and bobs an
entity. The gem requires the .NET 8 SDK (`dotnet`) to compile managed scripts.

1. **Tour C# Spinner** has a C# Script component set to
   `ToolsTour.TourSpinner`.
2. Install the .NET 8 SDK (`dotnet`) to compile and run the spinner. Without it,
   each component activation logs one compile error and the spinner does not
   move.
3. With .NET 8 installed, run `csharp_rebuild` from the Editor console, then
   press **Ctrl+G**.

### 07 — Soft Body

The **Soft Body** component simulates the mesh with XPBD. The sample soft-body
mesh starts above its pedestal; the component uses the CPU solver by default.

1. Select **Tour Soft Body** and inspect **Add Component → Physics → Soft Body**.
2. Confirm the solver is **CPU** and the ground collision is enabled.
3. Press **Ctrl+G** and watch the mesh fall and deform against the ground.
4. Change compliance or pressure, re-enter game mode, and compare the motion.

### 08 — Fluid & Wind

**Fluid Volume** simulates particles in a bounded box. **Wind** supplies an
analytic wind field that the fluid can sample.

1. Select **Tour Fluid Pool** and inspect **Fluid Volume**; its visualization
   is set to spheres and its container is enabled.
2. Select **Tour Wind** and inspect **Wind**.
3. Press **Ctrl+G** to watch the fluid settle and respond to wind.
4. Change the wind speed or fluid preset, then re-enter game mode.

### 09 — Replay

The **Replay Tracker** records entity transforms. The level has tracked
physics balls on a ramp. The Replay gem's console commands are:

```text
replay_record tools_tour
replay_stop
replay_play tools_tour
replay_pause
replay_pause 0
replay_seek 2
replay_speed 0.5
replay_stop_playback
```

1. Press **Ctrl+G** and let the balls roll down the ramp.
2. Open the Editor console and run `replay_record tools_tour`.
3. After the motion, run `replay_stop`; the demo is saved under
   `user/Replays/tools_tour.replay`.
4. Run `replay_play tools_tour`, scrub with `replay_seek 2`, and stop playback.

### 10 — Video Texture

The station is prewired with a Video Texture component, the gem's
attachment-image target, and a screen material that samples that target. This
decoder accepts MPEG-1 `.mpg`/`.mpeg` video, not arbitrary MP4 files.

The checked-in clip was generated with:

```sh
ffmpeg -f lavfi -i testsrc2=size=320x240:rate=24 -t 3 -an \
  -c:v mpeg1video -q:v 8 -y Videos/tour.mpg
```

1. Select **Tour Video Screen** and inspect the preassigned **Video** and
   **Target texture** properties.
2. Inspect its material and confirm **Base Color > Texture** uses
   `Assets/ToolsTour/VideoTextureTarget.attimage`.
3. Press **Ctrl+G**; playback starts automatically and loops.

### 11 — Scene View / F10 eject

The viewing spot beside the station is a safe place to pause and inspect the
scene. Use the Editor's game-mode eject control (**F10**) to return to the
Editor without closing the level, then inspect or select station entities.

1. Press **Ctrl+G** and fly to the viewing spot.
2. Press **F10** to eject from game mode.
3. Inspect the station roots and components in the Outliner and Inspector.
4. Press **Ctrl+G** again to resume.

### 12 — AI Assistant

The **Tools → AI Assistant** panel is provided by LLMAssist. This is a
guide-only station: it deliberately contains no API key, endpoint, or secret.

1. Open **Tools → AI Assistant**.
2. Open its **Settings** tab and choose a provider.
3. Enter your own API key locally; LLMAssist stores keys per user outside the
   project.
4. Ask a question about the selected scene or project.
