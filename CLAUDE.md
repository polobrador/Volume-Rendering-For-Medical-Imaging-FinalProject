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
- The CPU converts this list into a **1D lookup texture** (`buildLookupTable`, 4096 entries for HU −1024…3071, `GL_RGBA32F`: rgb = class colour, a = sigma per mm; `GL_NEAREST`, clamp-to-edge). The shader samples the volume (trilinear HU, post-classification), maps HU to `u = (HU + 1024 + 0.5) / 4096` and reads the texel; X-ray mode uses only `.a` (sigma per mm), emission-absorption also uses `.rgb`. If class ranges overlap, the first visible class in the list wins.
- **Structure isolation = toggling class visibility**: a hidden class writes `sigma = 0` into the lookup, so it no longer absorbs.

### Extra mode: emission-absorption (implemented 2026-11-28, step 9)

- Front-to-back compositing reusing the **same** transfer function:
  `alpha = 1 - exp(-sigma * stepSize)`, `C += (1 - A) * alpha * color`, `A += (1 - A) * alpha`.
- `res/shaders/dicom_emission_absorption.fs`, selected with **Render mode** in section 3 (X-ray stays the default and is bit-identical to before). The colour is the emission assigned by the transfer function (no lights, no shading); `final = C + (1 - A) * background`, early stop at A > 0.99. Each mode has its own absorption scale (`VolumeMaterial::absorptionScale`, defaults X-ray 1.0, emission-absorption 2.0); switching sets the background (white / dark grey 0.1). The uniforms, `intersectAABB`, `lookupTransferFunction` and the ray setup are duplicated verbatim in both shaders (marked "SHARED CODE"; the framework has no GLSL #include and prepends macros before #version), so keep them in sync.

### Current state vs. target (as of 2026-11-28)

- **Implemented (2026-11-28, step 8a):** `res/shaders/dicom_volume.fs` does absorption-only ray marching in **physical units** (step `u_step_mm` in mm of patient space, local-to-mm matrix L from `buildVolumeModelMatrix`) with **sigma from the transfer function** (`lookupTransferFunction(hu).a` × `u_global_absorption_scale`). The window center/width now only affects the 2D preview. Default classes: Lung −900..−500, Fat −150..−50, Soft tissue −49..149, Contrast vessels 150..299, Bone 300..3071 HU (`defaultTissueClasses`). **Step 8b (2026-11-28):** class HU ranges are editable (whole HU, −1024..3071; overlap warning, first visible class wins), presets (`applyPreset`: All tissues, Bone only, Bone + vessels, Lungs, Organs / soft tissue, Reset to defaults) and an HU histogram (`computeHuHistogram`, 256 bins of 16 HU, padding subtracted from the air bin, plotted over the loaded volume's own HU range, log or linear count, visible classes drawn as bands). After the histogram is computed, the CPU copy of the voxel data is freed; changing the data requires **Load volume** again.

## 3. Build and run

Windows / Visual Studio 2022 is tested. macOS (Apple Silicon or Intel) is expected to work but untested: the context requests OpenGL 4.1 core + forward-compatible (the newest macOS offers), so shaders must stay at `#version 410 core` or lower and must not use removed compatibility features. Linux is not tested. Full teammate steps (Windows and macOS) are in `README.md`.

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
- In the app, open **1. Data**: enter a folder → **Inspect** → pick an acquisition → **Load volume** (assembles, uploads and displays it; blocks the UI for a few seconds). **2. Slice preview** shows one slice with its own window center/width (2D only); **3. Rendering** has the transfer function (per class: visible + sigma per mm), the global absorption scale and the step size (mm).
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
| Rendering: material + uniforms, transfer function texture | `src/graphics/material.{h,cpp}` | `VolumeMaterial` (`useDicomVolume`, `clearDicomVolume`, `uploadTransferFunction` on `transferFunctionDirty`; not drawn while no CT texture is set) |
| Transfer function (CPU): tissue classes → HU→sigma table, HU histogram, presets | `src/graphics/transfer_function.{h,cpp}` | `TissueClass`, `defaultTissueClasses`, `buildLookupTable`, `kTransferFunctionMinHu`/`kTransferFunctionEntries`, `computeHuHistogram` (`kHistogramBins`), `applyPreset` |
| Rendering: ray marchers | `res/shaders/basic.vs`, `res/shaders/dicom_volume.fs` (X-ray, main mode), `res/shaders/dicom_emission_absorption.fs` (extra colour mode) | `VolumeMaterial::renderMode` picks the shader |
| GUI: two fixed side panels (left: title, FPS, 1. Data, 2. Slice preview; right: 3. Rendering with camera buttons, View) and workflow; the 3D view is rendered only between the panels (`glViewport` + camera aspect in `render()`) | `src/application.cpp` | `renderGUI` (`beginSidePanel`, `showError`/`showWarning`/`tooltip`) → `renderViewSection`, `setCameraView`, `renderDataSection`/`renderPreviewSection`/`renderRenderingSection` (+ `renderHuHistogram`); `inspectFolder`, `selectAcquisition`, `loadSelectedVolume`, `loadPreviewSlice`, `updatePreviewTexture`. Transfer function, absorption scale and step live in `VolumeMaterial`; the 2D window lives in `Application` (`previewWindowCenter/Width`). |
| Framework (camera, scene nodes, mesh, shader, texture) | `src/framework/`, `src/graphics/` | |
| Build | `CMakeLists.txt` | |
| Change log | `Agent_Timeline.md` | |
| Code audit (2026-11-28) and agreed cleanup order | `docs/Copilot_Code_Audit.md` | |

**Agreed cleanup order** (details in `docs/Copilot_Code_Audit.md`): 1) remove VDB (done 2026-11-28) · 2) remove report/CLI (done 2026-11-28) · 3) make the repository buildable from a fresh clone (done 2026-11-28: vcpkg manifest) · 4) simplify the reader and rename it to `DicomLoader` (done 2026-11-28) · 5) padding as air (done 2026-11-28) · 6) physical units in the shader (done 2026-11-28) · 7) one-button GUI (done 2026-11-28) · 8) transfer function with an HU histogram (8a core and 8b histogram/range editing/presets done 2026-11-28) · 9) optional extras (emission-absorption colour mode done 2026-11-28; still open: camera inside the volume, audit 1.6).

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
