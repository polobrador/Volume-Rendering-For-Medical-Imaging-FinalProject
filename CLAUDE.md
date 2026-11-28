# CLAUDE.md

Guidance for Claude Code (and for group members) working in this repository.

## 1. Project context

- University group prototype for the **Advanced Computer Graphics** course: **direct volume rendering of medical CT data** (DICOM series).
- Built on top of the course lab framework (`ACGFrameworkStudent`: GLFW + GLEW + GLM + ImGui, a scene of nodes, materials and shaders). DICOM support uses **GDCM**.
- The original lab content — the VDB bunny cloud (`res/3D textures/bunny_cloud.vdb`, easyVDB, `homogeneous/heterogeneous/emissionabsorption/scattering.fs`, the **Use VDB bunny** switch) — was **removed on 2026-11-28** (cleanup step 1). Do not reintroduce it.

## 2. Rendering design (agreed with our teacher)

### Main mode: absorption-only (X-ray / Beer-Lambert)

```
pixel = background * exp( - sum_over_samples( sigma(HU) * stepSize ) )
```

- No emission, no scattering, no lights. The volume only attenuates the background (light background → dense tissue appears dark).
- `HU` is the CT modality value (Hounsfield units) after DICOM rescale slope/intercept.

### The transfer function is the core of the project

- A small list of **tissue classes**, each with: `name`, `HU min`, `HU max`, `color`, `absorption coefficient (sigma)`, `visible`.
- The CPU converts this list into a **1D lookup texture** (HU range → color + sigma). The shader samples the volume, maps HU to a texture coordinate and reads sigma (and color) from the lookup.
- **Structure isolation = toggling class visibility**: a hidden class writes `sigma = 0` into the lookup, so it no longer absorbs.

### Later extra mode: emission-absorption

- Front-to-back compositing reusing the **same** transfer function:
  `alpha = 1 - exp(-sigma * stepSize)`, `C += (1 - A) * alpha * color`, `A += (1 - A) * alpha`.
- Only after the absorption-only mode + transfer function work.

### Current state vs. target (as of 2026-11-28)

- `res/shaders/dicom_volume.fs` does absorption-only ray marching in **physical units**: the step length is in mm of patient space (`u_step_mm`) and sigma is in 1/mm (`u_absorption_per_mm`); the local-to-mm matrix L is built from the same half-axis vectors as the volume model matrix (`buildVolumeModelMatrix` in `application.cpp`). Density still comes from the **window center/width** mapping (0..1) times that single sigma, not yet from a transfer function. Replacing that with the 1D lookup texture is the next main step; its sigma values must be per mm.

## 3. Build and run

Windows / Visual Studio 2022 only (Mac and Linux are not tested). Full teammate steps are in `README.md`.

- Prerequisites: Visual Studio 2022 ("Desktop development with C++"), CMake, Git, and a local vcpkg clone (bootstrapped once).
- **All dependencies come from the vcpkg manifest `vcpkg.json`** (manifest mode): glfw3, glew, glm, imgui (`glfw-binding`, `opengl3-binding`), imguizmo and gdcm. Versions are pinned by `builtin-baseline`. There is no `libraries/` folder, no submodule and no `vcpkg install` step. To add or change a dependency, edit `vcpkg.json` and the matching `find_package`/`target_link_libraries` lines in `CMakeLists.txt`.
- The first configure builds all dependencies into `build/vcpkg_installed/` and takes about 10–20 min; later configures are fast (vcpkg binary cache).

Configure and build from the repo root (each member fills in their own vcpkg root):

```console
cmake -S . -B build -G "Visual Studio 17 2022" -DCMAKE_TOOLCHAIN_FILE=<your-vcpkg-root>/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Debug
```

Target: `ACG`, the interactive application (startup project in the generated `build/ACG.sln`). All `src/` sources, including `src/dicom/`, are compiled directly into it. The vcpkg toolchain copies the dependency DLLs (GDCM, GLEW, …) next to `ACG.exe` automatically. ImGui backend headers are included without the `backends/` prefix (`"imgui_impl_glfw.h"`), because vcpkg installs them flat.

Run:

- `ACG` must run with the **repository root as working directory** (it loads `res/...` with relative paths). Visual Studio is already configured for this (`VS_DEBUGGER_WORKING_DIRECTORY`). From a terminal: `cd` to the repo root and run `build\Debug\ACG.exe`.
- In the app, open **1. Data**: enter a folder → **Inspect** → pick an acquisition → **Load volume** (assembles, uploads and displays it; blocks the UI for a few seconds). **2. Slice preview** shows one slice; **3. Rendering** has the live window center/width (2D and 3D), absorption (per mm) and step size (mm).
- Test data lives in `res/DICOM/` (local, not committed; e.g. `series-000003` has two acquisitions with 217 and 284 slices).

There is no automated test suite; "testing" means building and checking behavior in the app.

## 4. Where things are

| Stage | File(s) | Key functions |
|---|---|---|
| DICOM header reading, series/acquisition grouping, slice ordering, geometry validation | `src/dicom/dicom_loader.{h,cpp}` | `DicomLoader::inspectFolder` (internal: `SliceHeader`, `readSlice`, `sliceNormal`, `summarizeAcquisition`), structs `DicomAcquisitionSummary`, `DicomFolderInspection` |
| Pixel decoding (8/16-bit monochrome, rescale → HU, padding → air −1000 HU) | `src/dicom/dicom_loader.cpp` | `DicomLoader::decodeMonochromeSlice`, struct `DicomSlicePixels` |
| Volume assembly on CPU (stack decoded slices in sorted order) | `src/dicom/dicom_loader.cpp` | `DicomLoader::assembleVolume`, struct `DicomVolume` |
| GPU upload (`GL_R32F` volume of HU values, size checks, GL error check) | `src/application.cpp` | `Application::uploadDicomVolumeTexture`, `resetDicomVolume` |
| Model matrix + local-to-mm matrix L (DICOM orientation/spacing, LPS → scene rotation) | `src/application.cpp` | `buildVolumeModelMatrix` (pure function, anonymous namespace) |
| Rendering: material + uniforms | `src/graphics/material.{h,cpp}` | `VolumeMaterial` (`useDicomVolume`, `clearDicomVolume`; not drawn while no CT texture is set) |
| Rendering: ray marcher | `res/shaders/basic.vs`, `res/shaders/dicom_volume.fs` | |
| GUI (sections 1. Data, 2. Slice preview, 3. Rendering) and workflow | `src/application.cpp` | `renderGUI` → `renderDataSection`/`renderPreviewSection`/`renderRenderingSection`; `inspectFolder`, `selectAcquisition`, `loadSelectedVolume`, `loadPreviewSlice`, `updatePreviewTexture`. Window/absorption/step values live in `VolumeMaterial`. |
| Framework (camera, scene nodes, mesh, shader, texture) | `src/framework/`, `src/graphics/` | |
| Build | `CMakeLists.txt` | |
| Change log | `Agent_Timeline.md` | |
| Code audit (2026-11-28) and agreed cleanup order | `docs/Copilot_Code_Audit.md` | |

**Agreed cleanup order** (details in `docs/Copilot_Code_Audit.md`): 1) remove VDB (done 2026-11-28) · 2) remove report/CLI (done 2026-11-28) · 3) make the repository buildable from a fresh clone (done 2026-11-28: vcpkg manifest) · 4) simplify the reader and rename it to `DicomLoader` (done 2026-11-28) · 5) padding as air (done 2026-11-28) · 6) physical units in the shader (done 2026-11-28) · 7) one-button GUI (done 2026-11-28) · 8) transfer function with an HU histogram · 9) optional extras.

## 5. Standing rules

1. **SIMPLICITY FIRST.** This is a prototype that every group member must understand and explain in class. Always choose the simplest working method, even with limitations; **document the limitations instead of adding complexity**. No premature optimization, no extra abstraction layers.
2. **Timeline after every change.** After ANY change to code, shaders or build files, append an entry to `Agent_Timeline.md` under a `## YYYY-MM-DD` heading for the current date (reuse the heading if it already exists):
   ```markdown
   ### <Title>
   - **Files:** ...
   - **What changed:** ...
   - **Why:** ... (including the graphics/DICOM concept involved)
   - **How to test:** ...
   - **Limitations:** ...
   ```
   Write for a classmate who must explain this code in a presentation.
3. **Plan first for multi-file changes.** For changes touching more than one file, propose a plan first and wait for approval before editing.
4. **One feature per step; the project must compile after every step.**
5. **Never silently downsample data; report errors visibly** (in the GUI and/or console), never fail quietly.
