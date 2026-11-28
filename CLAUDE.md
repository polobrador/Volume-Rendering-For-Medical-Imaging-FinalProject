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

- `res/shaders/dicom_volume.fs` already does absorption-only ray marching, but density comes from the **window center/width** mapping times a single `u_abs_coeff`, not yet from a transfer function. Replacing that with the 1D lookup texture is the next main step.

## 3. Build and run

Prerequisites (see `README.md` for full platform notes):

- CMake ≥ 3.9, a C++20 compiler (the team uses Visual Studio 2022 on Windows).
- Libraries in `libraries/` (glfw, glew-cmake, glm, imgui). They are listed in `.gitmodules` but are **not** tracked by git (`libraries/*` is ignored), so `git submodule update --init --recursive` does not fetch them; each member currently has local copies. See cleanup step 3.
- **GDCM must be installed separately** (CMake uses `find_package(GDCM REQUIRED)`). The team installs it through **vcpkg**: `vcpkg install gdcm:x64-windows`. CMake downloads the two ImGuizmo files itself.

Configure and build (Windows, from the repo root; each member fills in their own vcpkg root):

```console
mkdir build
cd build
cmake .. -G "Visual Studio 17 2022" -DCMAKE_TOOLCHAIN_FILE=<your-vcpkg-root>/scripts/buildsystems/vcpkg.cmake
cmake --build . --config Debug
```

Targets:

- `ACG` — the interactive application (startup project in the generated `build/ACG.sln`).
- `DICOMMetadataReport` — command-line DICOM tool.
- `dicom_metadata` — static library with the DICOM reader, used by both.

Run:

- `ACG` must run with the **repository root as working directory** (it loads `res/...` with relative paths). Visual Studio is already configured for this (`VS_DEBUGGER_WORKING_DIRECTORY`). From a terminal: `cd` to the repo root and run `build\Debug\ACG.exe`.
- In the app, use the **DICOM CT Folder Inspection** panel: enter a folder → **Inspect** → pick acquisition → **Assemble CPU volume** → **Upload 3D texture to GPU** → **Render CT volume**.
- CLI examples (from repo root):
  ```console
  build\Debug\DICOMMetadataReport.exe <file-or-folder> res/DICOM/metadata_report.txt
  build\Debug\DICOMMetadataReport.exe --inspect-folder <series-folder>
  build\Debug\DICOMMetadataReport.exe --inspect-slice <file.dcm>
  build\Debug\DICOMMetadataReport.exe --assemble-volume <series-folder> 1
  ```
- Test data lives in `res/DICOM/` (local, not committed; e.g. `series-000003` has two acquisitions with 217 and 284 slices).

There is no automated test suite; "testing" means building and checking behavior in the app or CLI.

## 4. Where things are

| Stage | File(s) | Key functions |
|---|---|---|
| DICOM header reading, series/acquisition grouping, slice ordering | `src/dicom/dicom_metadata_reader.{h,cpp}` | `DicomMetadataReader::inspectFolder`, structs `DicomAcquisitionSummary`, `DicomFolderInspection` |
| Pixel decoding (8/16-bit monochrome, rescale → HU, padding mask) | `src/dicom/dicom_metadata_reader.cpp` | `DicomMetadataReader::decodeMonochromeSlice`, struct `DicomSlicePixels` |
| Volume assembly on CPU (stack slices, validate geometry, slice-step vector) | `src/dicom/dicom_metadata_reader.cpp` | `DicomMetadataReader::assembleVolume`, struct `DicomVolume` |
| Text report / CLI | `tools/dicom_metadata_report.cpp`, `DicomMetadataReader::writeReport` | |
| GPU upload (`GL_R32F` volume + `GL_R8` padding mask, size checks) | `src/application.cpp` | `Application::uploadDicomVolumeTexture`, `releaseDicomVolumeTexture` |
| Model matrix (DICOM orientation/spacing, LPS → scene rotation) | `src/application.cpp` | **Render CT volume** button code in `renderGUI` |
| Rendering: material + uniforms | `src/graphics/material.{h,cpp}` | `VolumeMaterial` (`useDicomVolume`, `clearDicomVolume`; not drawn while no CT texture is set) |
| Rendering: ray marcher | `res/shaders/basic.vs`, `res/shaders/dicom_volume.fs` | |
| GUI (DICOM panel, 2D slice preview, window controls) | `src/application.cpp` | `Application::renderGUI`, `loadDicomPreviewSlice`, `updateDicomPreviewTexture` |
| Framework (camera, scene nodes, mesh, shader, texture) | `src/framework/`, `src/graphics/` | |
| Build | `CMakeLists.txt` | |
| Change log | `Agent_Timeline.md` | |
| Code audit (2026-11-28) and agreed cleanup order | `docs/Copilot_Code_Audit.md` | |

**Agreed cleanup order** (details in `docs/Copilot_Code_Audit.md`): 1) remove VDB (done 2026-11-28) · 2) remove report/CLI · 3) make the repository buildable from a fresh clone: glfw, glew, glm and imgui are ignored by git and are not real submodules; propose the simplest way (e.g. vcpkg, like GDCM) · 4) simplify the reader and rename it to `DicomLoader` · 5) padding as air · 6) physical units in the shader · 7) one-button GUI · 8) transfer function with an HU histogram · 9) optional extras.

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
