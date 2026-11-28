# Agent Timeline

This file records project changes made with the coding agent and why they were made. Add a dated entry whenever future changes are made.

## 2026-11-26

### Clarifying GDCM installation for new clones

- Documented that cloning the repository does not install GDCM and that CMake requires a separately installed development package through `find_package(GDCM REQUIRED)`.
- Clarified the supported package-install examples and the `GDCM_DIR` override, and distinguished the small ImGuizmo files CMake downloads from GDCM.
- Kept GDCM as an external prerequisite rather than fetching/building it implicitly, because its native build is platform-dependent and can be lengthy.

### DICOM metadata report reader and command-line tool

- Added a standalone GDCM-backed reader that reports selected DICOM metadata to a text file.
- Added GDCM discovery/linking and a `DICOMMetadataReport` command-line target, then documented how to build and run the tool.
- Kept direct patient identifiers out of the report so it is safer to use for technical inspection and later browsing.
- Added report details for image dimensions, spacing, orientation, rescale values, window settings, and pixel format because those fields explain how DICOM values should later be interpreted and rendered.

### Whole-folder CT series analysis

- Extended the report tool to recursively scan folders and group CT instances by series, acquisition number, and temporal position.
- Ordered slices using patient-space positions rather than filenames or instance numbers, and reported repeated positions and geometry variation.
- Added this because a CT volume commonly consists of many single-frame DICOM files, and mixing separate acquisitions can create an invalid stack.
- Analyzed the supplied `series-000003` folder: it contains two acquisition groups with 217 and 284 slices.

### In-app folder inspection

- Added structured acquisition summaries and a **DICOM CT Folder Inspection** panel for choosing a folder and viewing acquisition geometry.
- Added a command-line header inspection mode and documented both inspection workflows.
- Kept this stage header-only so the series grouping and geometry can be understood before introducing pixel decoding or rendering.

### Single-slice decoding and 2D preview

- Added GDCM pixel decoding for single-frame, single-sample monochrome 8-bit and 16-bit DICOM images.
- Converted stored pixel samples to modality values using the DICOM rescale slope and intercept; tracked pixel padding separately.
- Added MONOCHROME1/MONOCHROME2 handling and DICOM linear window center/width mapping for grayscale display.
- Added acquisition and slice selection plus a 2D preview to the in-app panel, with controls for changing window center and width.
- Added `DICOMMetadataReport --inspect-slice <file.dcm>` to check decoding and summarize dimensions, rescaled value range, and suggested window settings without opening the GUI.
- This is the next contained step toward volume rendering: it verifies that one 2D image can be decoded and interpreted before stacking slices or uploading a 3D texture.
- At this stage no 3D volume assembly, trilinear sampling, or DICOM volume rendering had been added; the existing VDB renderer remained unchanged.

### Full-resolution CPU volume assembly

- Added an acquisition loader that decodes every ordered slice and stores modality values and a padding mask in contiguous `(column, row, slice)` order.
- Validated each decoded slice against the inspected dimensions, orientation, in-plane pixel spacing, and expected patient-space position on the volume grid; this prevents stacking changed or geometrically inconsistent files.
- Calculated the full 3D slice-step vector from actual patient positions, so regular acquisitions with a consistent in-plane shift are represented correctly rather than assuming slices move only along the orientation normal.
- Added GUI and command-line actions to assemble an acquisition and report dimensions, physical spacing, non-padding value range, and CPU storage estimate. Allocation failures are reported without silently reducing resolution.
- This step creates and validates the CPU-side volume needed before GPU upload and interpolation; it does not alter the VDB renderer or perform 3D rendering.

### Uploading the CT volume as a 3D GPU texture

- Added an explicit GUI action to upload the assembled modality-value array into a full-resolution `GL_R32F` OpenGL 3D texture, with `GL_LINEAR` filtering and clamp-to-edge addressing; uploaded the padding mask separately as `GL_R8` so padding information is preserved for later rendering.
- Added GPU maximum-dimension checks, an estimated texture-memory readout, and visible OpenGL/memory-allocation error messages so unsupported sizes do not silently downsample.
- Release the uploaded texture when its source acquisition/CPU volume changes and when the application shuts down, preventing stale GPU data and resource leaks.
- This separates GPU storage from rendering integration; the VDB bunny remains active unless explicitly switched to the uploaded CT.

### Rendering the uploaded CT volume

- Added a DICOM ray-marching shader that maps rescaled CT modality values through the current window center/width and treats the uploaded padding mask as empty samples.
- Added source switching in `VolumeMaterial`: the DICOM texture can be rendered with the CT shader, and the original VDB shader/texture remains available through **Use VDB bunny**.
- Built the volume model transform from DICOM row/column orientation, in-plane spacing, and the measured slice-step vector so the proxy cube reflects acquisition orientation and physical aspect ratio.
- Set a voxel-informed starting ray step and exposed a DICOM step-size control; this connects the already-uploaded `GL_LINEAR` intensity texture to hardware 3D linear sampling while keeping the renderer separate from the VDB path.

> **Note (added 2026-11-28):** the text report (`writeReport`) and the `DICOMMetadataReport` command-line tool described in the entries above were removed on 2026-11-28; see "Removing the text report and command-line tool (cleanup step 2)" below.

> **Note (added 2026-11-28):** the padding mask described in the entries above (the separate `GL_R8` padding texture and the shader branch that skipped padding samples) was removed on 2026-11-28. Padding is now stored as air (−1000 HU); see "Pixel padding stored as air (cleanup step 5)" below.

## 2026-11-27

### Upright torso orientation for the CT volume

- `src/application.cpp` (**Render CT volume**): the volume model matrix is now `patientToWorld * model`, where `patientToWorld` is a fixed rotation from DICOM patient space to scene space.
- Why: DICOM positions/orientations are in the patient LPS frame (+x patient left, +y posterior, +z superior), while the scene is Y-up with the default camera on +Z. Using patient coordinates directly as world coordinates laid the head-to-feet axis along world Z, so the torso appeared lying down and pointing at the camera.
- Mapping chosen: superior -> world +Y (upright), anterior -> world +Z (the patient faces the default camera), patient left -> world +X (patient's left appears on the viewer's right, as in a standard anterior view). The rotation has determinant +1, so the anatomy is not mirrored.
- The existing orientation/spacing/slice-step transform is kept, so the physical aspect ratio and acquisition geometry are unchanged; only the final placement in the scene is rotated. The camera's local position is still computed from the inverse model matrix, so ray marching needs no change.

### Absorption-only CT rendering (emission removed)

- `res/shaders/dicom_volume.fs`: replaced the emission-absorption integration with an absorption-only model. Each ray accumulates optical thickness from windowed CT density times the absorption coefficient, and the pixel is `background * exp(-opticalThickness)` (Beer-Lambert), similar to an X-ray projection.
- Why: the CT volume has no light sources that make it emit or scatter light, so adding an emitted colour had no physical basis. Absorption-only matches that setup.
- Removed the now-unused `u_emission_color` uniform from the DICOM shader. Padding voxels are still skipped, and the ray stops early once optical thickness exceeds -ln(0.01) (less than 1% of the background left), which gives the same result as before with fewer samples.
- `src/graphics/material.cpp`: in DICOM mode the material panel no longer shows the emissive colour, scattering, or isotropy controls (they only apply to the VDB shaders), and the source label now reads "DICOM CT (absorption-only, windowed density)". The VDB shaders are unchanged.
- Note: absorption-only rendering darkens the background, so the CT is easiest to see against a light **Background color** in the Scene panel. The default background (0.1 grey) gives very low contrast.

### White background by default for the CT view

- `src/application.cpp` / `src/application.h`: clicking **Render CT volume** now saves the current background colour and sets the background to white. Returning to the VDB volume restores the saved colour; this happens on **Use VDB bunny** and also when the CT texture is released (new folder, new acquisition, re-assembly, re-upload, shutdown).
- Why: the absorption-only CT shader can only darken the background, so with the default 0.1 grey the CT was almost invisible. White gives X-ray-like contrast (dense tissue dark, empty space white), while the VDB shaders keep their own background.
- The background can still be changed manually in the Scene panel while viewing the CT.
- Refactor: the "switch back to VDB" logic (VDB shader, identity model matrix, restored background) now lives in one `Application::switchToVdbVolume()` helper used by both the button and `releaseDicomVolumeTexture()`, so the two paths cannot drift apart.

> **Note (added 2026-11-28):** the VDB-related parts of the 2026-11-27 entries above (**Use VDB bunny**, the background save/restore, and `switchToVdbVolume`) were removed on 2026-11-28; see "Removing the VDB bunny path (cleanup step 1)" below. The white background is now set once at startup.

## 2026-11-28

### Project guide for the coding agent (CLAUDE.md)

- **Files:** `CLAUDE.md` (new), `Agent_Timeline.md`.
- **What changed:** Added a `CLAUDE.md` at the repository root with the project context, the rendering design agreed with our teacher, build/run instructions, a map of which files handle DICOM reading, decoding, volume assembly, GPU upload, rendering and GUI, and the standing working rules. No code, shader or build file was changed.
- **Why:** Claude Code reads `CLAUDE.md` automatically at the start of every session, so the design decisions and rules stay consistent between sessions and group members. The design it records: the main mode is absorption-only (Beer-Lambert, `pixel = background * exp(-sum(sigma(HU) * stepSize))`, like an X-ray), and the core of the project is a transfer function made of tissue classes (HU range, color, absorption coefficient, visible) baked on the CPU into a 1D lookup texture; hiding a class sets its sigma to 0, which isolates structures. Emission-absorption with front-to-back compositing (`alpha = 1 - exp(-sigma * stepSize)`) is a later extra mode using the same transfer function.
- **How to test:** Open `CLAUDE.md` and check it matches the team's understanding; start a new Claude Code session and confirm it follows the rules (e.g. proposes a plan before a multi-file change and adds a timeline entry).
- **Limitations:** The file describes the target design; the current shader still derives density from window center/width and a single absorption coefficient, not from the transfer function yet. The VDB bunny path is still in the code and is documented as to-be-removed. The file map must be updated when files move.

### Repository preparation before the code audit

- **Files:** `.gitignore`, `CLAUDE.md`, `Agent_Timeline.md`.
- **What changed:** `.gitignore` now ignores `res/DICOM/` and `*.dcm` (`build/` was already ignored). `CLAUDE.md` now says the team installs GDCM through vcpkg and configures with `-DCMAKE_TOOLCHAIN_FILE=<your-vcpkg-root>/scripts/buildsystems/vcpkg.cmake`. Checked git: no DICOM files are tracked or appear anywhere in the commit history.
- **Why:** DICOM files carry patient metadata (names, IDs, dates) in their headers, so local CT test data must never be committed. The vcpkg toolchain file lets CMake find GDCM automatically, so members don't hard-code their own install path.
- **How to test:** `git status` no longer lists `res/DICOM/`; `git check-ignore -v res/DICOM/<any-file>` names the `.gitignore` rule. A fresh configure with the toolchain flag finds GDCM.
- **Limitations:** `*.dcm` only catches files with that extension; DICOM files without an extension are protected only while they are inside `res/DICOM/`. Ignore rules don't remove files that were already committed (none were).

### Code audit of the 2026-11-26 DICOM implementation

- **Files:** `docs/Copilot_Code_Audit.md` (new), `CLAUDE.md`, `Agent_Timeline.md`. No code, shader or build file was changed.
- **What changed:** Saved a review-only audit of the DICOM reading, grouping, decoding, volume assembly, GPU upload, DICOM shader and material switching code. `CLAUDE.md` now points to it and lists the agreed cleanup order: remove VDB → remove report/CLI → simplify the reader and rename it to `DicomLoader` → padding as air → physical units in the shader → one-button GUI → transfer function with an HU histogram → optional extras.
- **Why:** That code was written by another AI tool, and every group member must be able to explain it. The audit confirms the DICOM concepts that were done correctly: rescale slope/intercept to get HU, signed pixels and Bits Stored, slice ordering by Image Position projected onto the slice normal, and slice spacing from positions rather than Slice Thickness. It also found the main rendering bug: the shader adds up absorption in local cube units instead of millimetres, so Beer-Lambert (`exp(-sum sigma * distance)`) is not physically scaled. Finally it lists the code that can be removed to keep the prototype simple.
- **How to test:** Read `docs/Copilot_Code_Audit.md`; each finding names a file and function that can be checked in the code.
- **Limitations:** Line numbers refer to commit `a1ea902` and will drift as the cleanup proceeds. The possible padding-value sign issue (finding 1.2) was not checked against the real data, because the CLI tool was not built at audit time.

### Removing the VDB bunny path (cleanup step 1)

- **Files:** `src/graphics/material.h`, `src/graphics/material.cpp`, `src/application.h`, `src/application.cpp`, `CMakeLists.txt`, `.gitmodules`, `README.md`, `CLAUDE.md`, `docs/Copilot_Code_Audit.md`. Deleted `res/shaders/homogeneous.fs`, `heterogeneous.fs`, `emissionabsorption.fs` and `scattering.fs`. Also deleted two local, untracked items: `libraries/easyVDB/` and `res/3D textures/bunny_cloud.vdb`.
- **What changed:**
  - `VolumeMaterial` now only renders the DICOM CT. The VDB loader (`loadVDB`, `estimate3DTexture`), the lab shader selector and the emission/scattering/light uniforms are gone.
  - `useVdbVolume` is replaced by `clearDicomVolume()`, which only clears the texture IDs. `VolumeMaterial::render` returns early while no CT texture is set, so the cube is not drawn before upload.
  - In `Application`, the Light scene node, **Use VDB bunny**, `switchToVdbVolume` and the background save/restore are removed. The background is white from startup.
  - easyVDB is removed from CMake and from `.gitmodules` (`git config --file .gitmodules --remove-section submodule.libraries/easyVDB`). It was never in the git index or `.git/config`.
  - The cleanup order has a new step 3: make the repository buildable from a fresh clone.
- **Why:** The bunny cloud was lab content and is not part of the CT project. Keeping it made the material a switch between two renderers; now there is one material, one shader and one data source. Concept: the CT renderer is absorption-only (Beer-Lambert, `background * exp(-opticalThickness)`), so it uses no lights. That is why the light node and its uniforms could go. A white background works like X-ray film: the volume can only darken it.
- **How to test:**
  - Build with `cmake --build build --config Debug` and run `ACG` from the repo root.
  - At startup you should see a white background and the grid, no volume, and no `.vdb` loading in the console.
  - Then Inspect → Assemble → Upload → **Render CT volume**: the CT should look exactly as before.
  - Inspect a new folder or switch acquisition: the volume should disappear without a crash.
- **Limitations:**
  - `light_list` (now empty) and `ambient_light` stay in `Application`, because the framework's `StandardMaterial` reads them. `StandardMaterial::render` was checked: with an empty list it takes its "no light" branch and never indexes the list. Nothing else reads `light_list`; the grid uses its own shader.
  - The **Render CT volume** button now stays visible after rendering; clicking it again re-applies the current window.
  - The 0.7-grey grid is faint on white.

### Removing the text report and command-line tool (cleanup step 2)

- **Files:** `CMakeLists.txt`, `src/dicom/dicom_metadata_reader.h`, `src/dicom/dicom_metadata_reader.cpp`, `README.md`, `CLAUDE.md`. Deleted `tools/dicom_metadata_report.cpp` and the `tools/` folder.
- **What changed:** About **530 lines removed** (545 deleted, 18 added in code, CMake and README).
  - **Reader:** deleted `writeReport`, `writeAcquisitionGroup`, `formatTag` and the `valueFor(slice, MetadataField)` overload. These held the second copies of the folder scan, the acquisition group key and the sorting/gap statistics; the copies the GUI uses (`inspectFolder`, `acquisitionGroupKey`, `summarizeAcquisition`) are unchanged.
  - **`metadataFields`:** the list lost its name and "purpose" strings (the names are now trailing comments). It also lost the 17 tags only the report read. The 12 tags folder inspection uses remain.
  - **CMake:** the `dicom_metadata` library and `DICOMMetadataReport` targets are gone. `src/dicom/` is compiled straight into `ACG`, which now links `gdcmMSFF` itself.
- **Why:** The report and CLI duplicated what the in-app panel already shows, and nearly half of the reader file existed only for them. Removing them leaves one path to explain: folder scan → group by Series UID + acquisition number + temporal position → sort slices by Image Position projected onto the slice normal → decode pixels (stored value × slope + intercept = HU) → stack into a volume. Pixel decoding was not touched: `decodeMonochromeSlice` reads its own tags (photometric, padding, window, rescale) straight from each file.
- **How to test:**
  - Build, then run `ACG` from the repo root. It should start, which also confirms the GDCM DLLs are still next to `ACG.exe` (the vcpkg toolchain copies them).
  - Inspect `res/DICOM/.../series-000003`: you should see the same acquisition list and labels as before (2 acquisitions, 217 and 284 slices) and the same spacing numbers.
  - The slice preview and windowing should work; Assemble → Upload → **Render CT volume** should look unchanged.
- **Limitations:** Without the GUI there is now no way to write a metadata report or inspect a series; the old code is in git history. The `SliceMetadata` tag map and the class name `DicomMetadataReader` are unchanged (that's cleanup step 4). Audit finding 1.2 (padding sign) could not be checked with the CLI and will be checked in the GUI during step 5. Old build outputs (`DICOMMetadataReport.exe`, `dicom_metadata.lib`) may still sit in `build/`; they are ignored by git and unused.

### All dependencies from a vcpkg manifest (cleanup step 3)

- **Files:** `vcpkg.json` (new), `CMakeLists.txt`, `src/framework/includes.h`, `src/main.cpp`, `.gitignore`, `README.md`, `CLAUDE.md`. Deleted `.gitmodules`, plus the local, untracked `libraries/` folder (~280 MB).
- **What changed:**
  - `vcpkg.json` lists every dependency: gdcm, glew, glfw3, glm, imgui (with the `glfw-binding` and `opengl3-binding` features) and imguizmo. Versions are pinned by `builtin-baseline` (vcpkg commit `99541cc`).
  - **CMake:** about 45 lines that built glfw, glew, glm and imgui from `libraries/` and downloaded ImGuizmo were replaced by one `find_package` per library and a single `target_link_libraries`. The three `GLM_*` defines now sit on `ACG`, and `-DGLEW_STATIC` is gone because vcpkg's GLEW is a DLL.
  - **Code:** the two ImGui backend includes lost their `backends/` prefix, because vcpkg installs those headers flat.
  - **README:** rewritten for Windows/Visual Studio only, with the exact steps after cloning.
- **Why:** Before this step a fresh clone could not build. `libraries/` was ignored by git and `.gitmodules` listed submodules git never tracked, so every member had hand-copied library folders at whatever versions they happened to download. ImGuizmo was downloaded from GitHub `master` at every configure, with no version and no checksum. We compared three fixes:
  - **(a) vcpkg manifest (chosen).** We already needed vcpkg and the toolchain flag for GDCM, so it adds no new tool or step; it even removes `vcpkg install gdcm`. Every library, ImGuizmo included, is pinned in one small file, and the CMake file got shorter.
  - **(b) Real git submodules.** These would need no CMake changes, but teammates must remember `--recurse-submodules`, GDCM would still need vcpkg (two mechanisms), and ImGuizmo would stay unpinned.
  - **(c) Committing the library sources.** This adds several thousand files of third-party code with no history and noisy diffs, and still doesn't cover GDCM.

  Concept: a *package manager in manifest mode* reads the dependency list from the repository, so cloning plus one configure command produces the same libraries for everyone.
- **How to test:**
  - Follow the README: run `cmake -S . -B build -G "Visual Studio 17 2022" -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake`, then `cmake --build build --config Debug`, then run `build\Debug\ACG.exe` from the repo root.
  - Verified 2026-11-28: the main `build/` and a fresh clone in a temporary folder outside the project (with these uncommitted changes applied) both configured and built. The clone had no `libraries/` folder, and all 14 DLLs (GDCM, GLEW, GLFW, …) were copied next to `ACG.exe`. `ACG` started and loaded GLEW 2.3.1, the cube mesh and the CT shader.
- **Limitations:**
  - On this machine the configure took 2 min (main build) and 23 s (clone), because vcpkg reused binaries from its cache. On a new machine the first configure compiles everything and takes about 10–20 min (GDCM is the slowest).
  - Library versions moved slightly: glfw 3.5.1 instead of a 3.6 development commit, imgui 1.93.0 instead of 1.93.1-dev, glm 1.0.3, ImGuizmo 1.10. None of them was modified locally.
  - Mac and Linux are not supported.
  - `libraries/` stays in `.gitignore`, so a teammate's old local copy can't be committed by accident.
  - The app was only started, not used: the DICOM load and render still need a manual check.

### Simplified DICOM loader, renamed to DicomLoader (cleanup step 4)

- **Files:** `src/dicom/dicom_loader.h` and `src/dicom/dicom_loader.cpp` (replacing `dicom_metadata_reader.{h,cpp}`), `src/application.h` (include), `src/application.cpp` (3 calls renamed), `CLAUDE.md`. `CMakeLists.txt` needed no change: it compiles every `src/dicom/*.cpp`.
- **What changed:**
  - **Size:** the loader `.cpp` went from **837 to 739 lines**. About 200 lines of code were removed and about 100 lines of explanatory comments were added.
  - **Plain struct:** the string-keyed tag map (`values` with keys like `"32:50"`, `valueFor`, `tagKey`, `metadataFields`) is replaced by a plain `SliceHeader` struct. It has one field per tag the code uses, each commented with its DICOM tag and meaning.
  - **One normal helper:** `sliceNormal()` (row direction × column direction) replaces three hand-written cross products. Vector maths inside the loader uses glm (`glm::cross`, `glm::dot`, `glm::dvec3` sums).
  - **Fewer checks in `assembleVolume`:** the second per-slice geometry check and the overflow/`max_size` checks are gone, and so are the geometry fields of `DicomSlicePixels`.
  - **Error messages:** the Bits Allocated and Bits Stored/High Bit errors are now separate and name the actual values (audit 1.7).
- **Why:** The tag map hid which header fields matter and made every lookup an opaque string search. The struct now documents the DICOM header we depend on. The repeated geometry and overflow checks added code without adding safety for a 64-bit desktop prototype.
- **How the loader works (for the presentation):**
  1. **Scan:** `inspectFolder` walks the folder recursively and reads only the header tags of each file (no pixels) into a `SliceHeader`. Files that are not DICOM, or not CT, are counted and skipped.
  2. **Group:** slices with the same Series Instance UID + Acquisition Number + Temporal Position belong to one acquisition. One series can hold several scans; series-000003 has two.
  3. **Sort and validate:** within a group, slices are sorted by Image Position projected onto the slice normal (`dot(position, normal)`), never by file name or Instance Number. The group is accepted as a volume only if every slice has the same size, orientation and pixel spacing, there are no duplicate positions or multi-frame files, and the slices are evenly spaced. Spacing is measured from the positions, not from Slice Thickness. The average 3D step between slices becomes the volume's z axis.
  4. **Decode:** `decodeMonochromeSlice` lets GDCM decompress the pixels, keeps the Bits Stored bits, sign-extends signed pixels, marks Pixel Padding values, and converts each stored value to HU with `value × Rescale Slope + Rescale Intercept`.
  5. **Assemble:** `assembleVolume` decodes the slices in sorted order and appends them into one array (column fastest, then row, then slice), ready for the 3D texture upload.
- **How to test:**
  - Build, run `ACG`, Inspect `series-000003` and check the same two acquisitions (217 and 284 slices) and spacing values. Then Assemble, Upload and Render: the image should be unchanged.
  - Verified 2026-11-28 with a throwaway test program: the old reader (from `HEAD`) and the new loader were run on all 5 local series. Their outputs were byte-identical: 10 acquisitions with the same labels, geometry values (17 digits), flags and slice order, and 4 assembled volumes with identical checksums of every HU value and padding byte.
- **Limitations:**
  - **Geometry is validated only at inspection.** If DICOM files are changed or replaced on disk between **Inspect** and **Assemble**, the new orientation, spacing or positions are not detected; only a change of image size is caught. That check stays as a buffer-size safety, so the volume array always has exactly rows × columns values per slice.
  - Without the overflow checks, an absurdly large series (beyond 64-bit sizes) is no longer reported specially. A normal out-of-memory case is still reported through the `bad_alloc` catch.
  - The multi-frame error message no longer mentions "slice-preview step".
  - Padding handling is unchanged (cleanup step 5).

### Pixel padding stored as air (cleanup step 5)

- **Files:** `src/dicom/dicom_loader.h`, `src/dicom/dicom_loader.cpp`, `src/application.h`, `src/application.cpp`, `src/graphics/material.h`, `src/graphics/material.cpp`, `res/shaders/dicom_volume.fs`, `README.md`, `CLAUDE.md`.
- **What changed:**
  - **Decode:** `decodeMonochromeSlice` now writes **air (−1000 HU, constant `kAirHu`)** into every padding pixel, so the 2D preview and the 3D volume follow the same rule. The padding mask is gone everywhere: from `DicomSlicePixels`/`DicomVolume`, the `GL_R8` texture upload, the `u_padding_texture` uniform and the shader's skip branch.
  - **Sign fix (audit 1.2):** for signed pixels, a Pixel Padding Value or Range Limit read as unsigned (> 32767) is converted back to its signed value (−65536).
  - **GUI:** after **Assemble** the panel shows the files' Pixel Padding Value in HU and how many voxels were replaced by air. The CPU and GPU memory estimates are now 4 bytes per voxel instead of 5.
- **Why:**
  - **What pixel padding is:** a CT scanner reconstructs a circular field of view, but DICOM images are square. The pixels in the corners outside that circle were never measured. The scanner fills them with a special stored value, the Pixel Padding Value (0028,0120); in our data −2000 stored, which is −3024 HU after the rescale.
  - **Why air:** these pixels contain no tissue. In absorption rendering (`background × exp(−Σ sigma × step)`) they should therefore not absorb, which is exactly how air behaves. Writing −1000 HU makes padding behave like air with no extra data, texture or shader code.
  - **It also removes the edge halo:** linear texture filtering no longer blends tissue with −3024 HU at the edge of the field of view, so the faint halo there goes away.
  - **Later:** the transfer function will give air sigma = 0, so padding automatically contributes nothing.
- **Result on our data (old mask vs new air values, all 5 series):**
  - The 4 assembled volumes are identical to the old ones everywhere except padding, where the value is now exactly −1000 HU.
  - All four have Pixel Padding Value **−3024 HU** and no range limit.
  - Replaced voxels: series-000003 acq. 1: 12,571,244 of 56,885,248 (22.1 %); series-000003 acq. 2: 16,452,688 of 74,448,896 (22.1 %); series-000004: 16,546,257 of 69,992,448 (23.6 %); series-000005: 10,875,540 of 51,118,080 (21.3 %).
  - About 21–24 % is what the area outside a circle inscribed in a square predicts (1 − π/4 ≈ 21.5 %).
  - The old code found exactly the same padding voxels, so the sign issue (audit 1.2) did not occur in these files. The fix stays as protection for files where GDCM reads the value as unsigned.
- **How to test:**
  - Run `ACG`, Inspect `series-000003`, then Assemble acquisition 1. The panel should show "Pixel Padding Value: -3024.0 HU" and "Voxels replaced by air (-1000 HU): 12571244 of 56885248 (22.1 %)".
  - Upload and Render with the default window: the image should look the same as before, perhaps without a faint ring at the edge of the field of view.
  - The 2D preview should look the same.
- **Limitations:**
  - Padding can no longer be distinguished from real air; both are −1000 HU.
  - With a window wide enough to include −1000 HU (e.g. a lung window), the padding region now absorbs exactly like the air inside the scan, where before it was skipped.
  - In a MONOCHROME1 preview, padding now shows like air instead of forced black.
  - The padding value shown in the GUI is taken from the first slice only. A series whose slices use different padding values is still converted correctly per slice, but the GUI shows only the first value.

### Physical units in the CT shader (cleanup step 6)

- **Files:** `res/shaders/dicom_volume.fs`, `src/graphics/material.h`, `src/graphics/material.cpp`, `src/application.cpp` (Render CT volume code), `CLAUDE.md`.
- **What changed:**
  - **Shader:** it now steps along each ray a fixed distance **in millimetres** and adds `density × sigma × stepMm`. sigma is in 1/mm. The old `u_step_size`/`u_abs_coeff` uniforms are replaced by `u_step_mm`, `u_absorption_per_mm` and three half-axis vectors (`u_half_axis_x/y/z_mm`), which together form the local-to-mm matrix L.
  - **One source for L and the model matrix:** the Render CT volume code computes the three half-axis vectors in mm once. The same vectors build the model matrix (`model = patientToWorld × modelScale × L`) and are passed to the shader as L, so the two can never disagree.
  - **GUI:** the material panel has **Absorption (per mm)** (logarithmic, 0.0001–0.05, shown as `%.4f`, default 0.002) and **Step size (mm)** (logarithmic, 0.05–5, shown as `%.2f`). The step defaults to half the smallest voxel spacing.
- **Why (concepts):**
  - **Beer-Lambert in physical units:** light passing through a material is attenuated as `I = I0 × exp(−∫ sigma(x) dx)`, where sigma is the attenuation per unit length and the integral runs along the ray in real distance. Our ray marcher approximates the integral with a sum: `opticalThickness = Σ sigma(sample) × stepLengthMm`, then `pixel = background × exp(−opticalThickness)`. This only means something if `stepLengthMm` really is a length in mm, and sigma is per mm.
  - **Why local units were wrong:** the proxy cube spans −1..1 on every axis, whatever the real size of the volume. Our CT has **0.9 × 0.9 × 2.5 mm voxels**, and series-000003 acquisition 2 is a **non-cubic 462 × 462 × 710 mm** box. So one local unit was 231 mm front–back and left–right, but 355 mm head–feet. The old shader added `density × 0.5 × localStep`, which works out to 0.0022 per mm for a front view but only 0.0014 per mm for a top view. The same tissue looked about 1.5× more absorbing from the front than from above, and a thin slab would have absorbed like a thick one.
  - **How the conversion works:** the local-to-mm matrix L has the volume's half edge vectors in mm as its columns, so a local vector `d` is `|L·d|` mm long. Per ray (direction `rayDir`, normalized in local space) the shader computes once:
    ```
    mmPerLocalUnit = length(L * rayDir)
    stepLocal      = stepMm / mmPerLocalUnit      // move this far in local space
    opticalThickness += density * sigmaPerMm * stepMm   // per sample
    ```
    The rotation from patient to scene space and the uniform scale that fits the volume into the scene don't change ratios of lengths, so L without them is exact.
- **Chosen numbers:**
  - **Default sigma 0.002 per mm.** The default camera looks from the front, where the old shader was equivalent to about 0.0022 per mm. 0.002 therefore keeps the default view looking nearly the same.
  - **Slider range 0.0001–0.05 per mm.** Over a 460 mm path at density 1, the minimum gives optical thickness ≈ 0.05 (nearly transparent) and the maximum ≈ 23 (black). For reference, real water at about 70 keV attenuates about 0.02 per mm. Our density is still a 0–1 window value, so the number is not yet physical; the transfer function (step 8) will make it so.
  - **Default step: half the smallest voxel spacing** (0.45 mm for 0.9 mm pixels), so no voxel is skipped in any direction.
- **How to test:**
  1. **Step-size independence:** Render CT volume, then set **Step size (mm)** to 0.45, 0.9 and 0.2. The image should barely change, because the integral does not depend on the step; only sampling noise (fine stripes, edge detail) differs. Before this change, the step was in local units, and the absorption was tied to it through the same unit mix-up.
  2. **Direction independence:** orbit from the front view to a top-down view along the body axis, then to a side view. Brightness should change only because the anatomy is thicker or thinner in that direction, not because of the direction itself. Before, a head–feet ray absorbed about 1.5× less per mm on this data.
- **Limitations:**
  - The default step doubles the samples per ray compared with before (0.45 mm instead of about 0.9 mm). If the frame rate drops on a weak GPU, raise **Step size (mm)**.
  - The last partial step before the ray exits the box is ignored, as before (an error below one step length).
  - Density is still the window mapping, not physical attenuation.
  - Not checked by running the app: the visual tests above.

### One-button GUI and a simpler application.cpp (cleanup step 7)

- **Files:** `src/application.h`, `src/application.cpp`, `src/graphics/material.h`, `src/graphics/material.cpp`, `src/main.cpp`, `src/dicom/dicom_loader.h` (comments only), `README.md`, `CLAUDE.md`.
- **What changed:**
  - **Workflow:** **Assemble CPU volume → Upload 3D texture to GPU → Render CT volume** became one **Load volume** button (`loadSelectedVolume`). It assembles, uploads and displays the volume, stops at the first failing stage, and names it in the error ("Assembly failed: …" / "GPU upload failed: …"). After loading, a short summary shows dimensions, spacing, HU range, padding and GPU memory.
  - **Panel layout:** three collapsible sections: **1. Data**, **2. Slice preview** and **3. Rendering**. The framework's Debugger section now starts collapsed.
  - **Live window:** window center/width are drag controls that update the 2D preview and the 3D view live; the **Apply window** button is gone. Moving the slice slider no longer overwrites the window (audit 1.4). The window is taken from the DICOM tags only when a new acquisition is selected.
  - **One owner for the render settings:** window, absorption and step live only in `VolumeMaterial`. The 2D preview reads the same values, and the absorption/step sliders moved from the Scene → Volume Node menu into section 3.
  - **Code structure:**
    - `buildVolumeModelMatrix` is a pure function returning the model matrix, the half-axis vectors of L and the default step, with the step 6 code and comments unchanged;
    - `resetDicomVolume()` replaces 4 repeated reset blocks;
    - the GUI is split into `renderDataSection`/`renderPreviewSection`/`renderRenderingSection`.
  - **Size:** `renderGUI` went from **303 lines to 28** (plus 70 + 24 + 18 lines for the three section functions). `application.cpp` went from 650 to 573 lines.
  - **State:** 10 flags/indices and 3 status strings were reduced to `ctVolumeTexture` (non-zero = loaded), `previewReady`, `previewSliceIndex` and three status strings (folder, load, preview).
  - **GL error check (audit 1.5):** all pending GL errors are cleared in a loop before the upload, then checked once afterwards.
  - **Naming and glm (audit 4.3, 4.5):** the CT texture is `ctVolumeTexture` in both `Application` and `VolumeMaterial`. The edge vectors are `xAxisMm/yAxisMm/zAxisMm`. `DicomVolume::rowSpacingMm`/`columnSpacingMm` got comments. The last hand-written length became `glm::length`.
  - **Dead code (audit 4.6):** removed the unused `count`/`ss` in the Scene GUI, the "T released" print, the commented-out example node and the empty `shutdown()`. `Application::instance = new Application()` in `main.cpp` became `= nullptr`; that second, unused Application was never read, because `init()` sets `instance` before any reader runs.
- **Why:** The old five-button flow exposed the internal pipeline stages to the user, needed many flags to track where it was, and mixed 300 lines of GUI with processing. Now the GUI only shows state and calls one function per action. Concept for the presentation: the **pipeline is still the same** — inspect → assemble (CPU, HU values) → upload (GPU 3D texture) → ray march — it just runs from one button.
- **How to test:**
  - Run `ACG`. Inspect `res/DICOM/.../series-000003`: slice 1 appears in **2. Slice preview** and the window fields show the file's window. Click **Load volume**: after a few seconds the summary appears and the CT renders as before.
  - Drag **Window center/width**: the 2D slice and the 3D view change together. Move the slice slider: the window stays.
  - Switch acquisition: the volume disappears, the preview shows slice 1, and the window resets from that acquisition's tags.
  - A series with `geometry ready: no` shows a disabled **Load volume** with an explanation.
  - The Debugger section starts collapsed.
- **Limitations:**
  - **Load volume blocks the UI** for a few seconds while about 200–300 slices are decoded; there is no threading or progress bar.
  - Each load resets the step size to half the smallest voxel spacing; the window and absorption are kept.
  - The CPU copy of the volume stays in memory after upload (about 200–300 MiB for our series), on purpose: step 8 needs it for the HU histogram.
  - Not checked by running the app: the GUI behaviour above. The build succeeded and the app starts with the shader compiled.

### Transfer function: HU → sigma lookup table (step 8a, core feature)

- **Files:** `src/graphics/transfer_function.h/.cpp` (new), `src/graphics/material.h/.cpp`, `res/shaders/dicom_volume.fs`, `src/application.h/.cpp`, `README.md`, `CLAUDE.md`.
- **What changed:**
  - **Data:** a list of `TissueClass` (name, HU min/max, colour, sigma per mm, visible) with defaults for a contrast-enhanced torso CT:

    | Class | HU range | Default sigma |
    |---|---|---|
    | Lung | −900..−500 | 0.0001/mm |
    | Fat | −150..−50 | 0.0003/mm |
    | Soft tissue | −49..149 | 0.0010/mm |
    | Contrast vessels | 150..299 | 0.0040/mm |
    | Bone | 300..3071 | 0.0080/mm |

    Air (below −900) and −499..−151 get sigma 0. The colour is stored but not used yet; it is for a later coloured X-ray step.
  - **Table:** `buildLookupTable()` turns the classes into 4096 values, one per HU from −1024 to 3071. Each value is the sigma of the first visible class covering that HU, else 0.
  - **Texture:** `VolumeMaterial` uploads the table as a 1D `GL_R32F` texture (`GL_NEAREST`, clamp-to-edge). It rebuilds the table only when a class changed (a dirty flag), releases the texture in its destructor, and reports upload errors in the GUI.
  - **Shader:** the windowed density and the window uniforms are gone. Each sample now does `sigma = lookup(HU) × u_global_absorption_scale` and `opticalThickness += sigma × stepMm`. Ray setup, the mm step, early termination and Beer-Lambert are unchanged.
  - **Window:** window center/width moved to the 2D preview only (`Application::previewWindowCenter/Width`, controls in section 2). Its formula and its reset-on-new-acquisition behaviour are unchanged.
  - **GUI (section 3):** per class, a visible checkbox and a logarithmic sigma slider (`%.4f`), with the HU range shown as text. Below them, a global absorption scale (default 1.0, logarithmic 0.1–10) and the step size.
- **Concepts (for the presentation):**
  - **What the transfer function is here:** a function from CT value to absorption, `sigma(HU)` in 1/mm. CT measures how strongly each voxel attenuates X-rays, in Hounsfield units. The transfer function decides how strongly each tissue type *should* absorb in our rendering, and that choice is what makes structures visible or invisible.
  - **Why a lookup table:** the shader evaluates `sigma(HU)` hundreds of times per pixel. Looping over the class list on the GPU would be slow and awkward. Precomputing one value per HU on the CPU turns it into one texture fetch, and the GPU only has to be told when the classes change.
  - **HU → texture coordinate:** `u = (HU − (−1024) + 0.5) / 4096`. Texel `i` covers `u ∈ [i/4096, (i+1)/4096)` and its centre is at `(i + 0.5)/4096`. The `+0.5` puts each whole HU exactly on its texel's centre, so `GL_NEAREST` returns the texel of the HU rounded to the nearest integer. Values outside −1024..3071 clamp to the first or last texel (air → 0, very dense bone/metal → bone).
  - **Where the lookup happens:** inside the ray-marching loop, once per sample: read HU from the 3D texture → look up sigma → `opticalThickness += sigma × stepMm`. At the end, `pixel = background × exp(−opticalThickness)`.
  - **Post-classification:** the 3D texture uses trilinear filtering, so each sample first gets an *interpolated HU* between the 8 nearest voxels, and only then is it classified. The alternative (classifying each voxel first, then interpolating sigma) blurs class boundaries differently and needs a texture rebuild for every transfer-function change.
  - **Structure isolation:** unticking a class writes sigma 0 for its HU range, so those voxels no longer absorb and the remaining structures show through. For example, hiding Fat and Soft tissue leaves only vessels and bone.
- **Default sigma values (path-length reasoning):**
  - **Soft tissue:** about 230 mm front to back × 0.001/mm = 0.23 optical thickness → transmittance e^−0.23 ≈ 0.79 (light grey), close to the previous image.
  - **Spine:** about 40 mm of bone adds 0.008 × 40 = 0.32 → 0.58 instead of 0.79, clearly darker. A 10 mm rib adds 0.08.
  - **Aorta:** about 25 mm of contrast adds 0.10.
  - **Lung and fat:** almost transparent (0.015 for 150 mm of lung, 0.009 for 30 mm of subcutaneous fat).
  - **Not physical:** bone is 8× soft tissue on purpose, so the skeleton stands out. Physically, bone attenuates only about 2–2.5× more at diagnostic X-ray energies.
- **First result:** X-ray view with only **Contrast vessels** and **Bone** visible: `docs/screenshots/step8a_bone_and_vessels.png`.
- **How to test:**
  1. Load a volume with all classes visible: it should look similar to before (light grey body), with bone and vessels clearly darker than soft tissue.
  2. Untick **Fat** and **Soft tissue**: only the skeleton and the contrast-filled vessels remain.
  3. Leave only **Bone** visible: only the skeleton remains.
  4. Untick all classes: the volume disappears and only the white background is left.
  - Also: move a class's sigma slider (that class gets lighter or darker) and the global scale (everything gets lighter or darker). Moving the 2D window should change only the slice preview, not the 3D view.
  - Verified 2026-11-28 with a throwaway program: the table and the shader's coordinate formula (simulated with NEAREST) give the expected sigma at every class boundary (−901/−900, −500/−499, −151/−150, −50/−49, 149/150, 299/300, and 3071/5000 clamped). Fractional HU round to the nearest integer (−49.6 → −50 → Fat). Hiding Fat and Soft tissue gives sigma 0 at −100 and 40 HU while vessels and bone keep theirs.
- **Limitations:**
  - **Similar HU cannot be separated:** organs with similar HU land in the same class. Liver, spleen, kidney and muscle are all "Soft tissue".
  - **The 150 HU boundary is approximate:** contrast-enhanced organs (liver, spleen, kidneys, about 100–150 HU) and contrast vessels overlap in reality, so a strongly enhancing organ can partly count as "vessel" and a weakly filled vessel as soft tissue.
  - **Banding:** class edges are hard steps in sigma, so smooth HU gradients can show visible bands.
  - **Thin shells at boundaries:** trilinear interpolation between very different tissues passes through the HU values in between. For example, bone (≈ 700 HU) next to fat (≈ −100 HU) gives samples at about 40–300 HU at the boundary, so a thin shell classified as soft tissue or contrast can appear around bones.
  - **Ranges are fixed** in the code for now (editing, a histogram and presets come in step 8b).
  - Not checked by running the app: the visual tests above. The build succeeded and the shader compiles at startup.

### Transfer function GUI: HU histogram, range editing, presets (step 8b)

- **Files:** `src/graphics/transfer_function.h/.cpp`, `src/application.h/.cpp`, `README.md`, `CLAUDE.md`.
- **What changed:**
  - **HU histogram:**
    - `computeHuHistogram()` counts the voxels in **256 bins of 16 HU** over −1024..3071, once per **Load volume**. Values outside the range go into the first or last bin.
    - The padding voxels (stored as air in step 5) are subtracted from the −1000 HU bin, so it counts only real air.
    - Section 3 shows it with a **log count scale** and the HU range under the plot. Hovering shows `HU a..b: N voxels`, and every visible class is drawn as a semi-transparent band in its stored colour. This is a GUI-only use of the colour; the renderer still ignores it.
  - **Freeing the CPU copy:** after the histogram is computed, the voxel data is freed (about 220–300 MiB for our series). Nothing else needed it: the GPU has its own copy, the 2D preview decodes its own slices, and the summary now computes the voxel count from the dimensions. This replaces the "keep the CPU copy" decision of step 7, which existed only for this histogram.
  - **Range editing:**
    - `TissueClass::minHu/maxHu` are now whole numbers (`int`). Each class row has a `DragIntRange2` (min ≤ max, clamped to −1024..3071) next to its checkbox and sigma slider.
    - Any change rebuilds the lookup table.
    - "First visible class wins" is kept, and an orange warning names every pair of visible classes whose ranges overlap.
  - **Presets:** `applyPreset()` with buttons for All tissues, Bone only, Bone + vessels, Lungs, Organs / soft tissue and Reset to defaults. Presets set visibility, sigma and global scale 1.0, but **keep edited ranges**; only Reset to defaults restores everything.
- **Why:** classes with hard-coded ranges only work for data that looks like the defaults. The histogram shows where a given scan's tissues actually lie, range editing lets you move a class onto them, and presets give one-click starting points for the presentation.
- **Why 16-HU bins:**
  - fat (≈ −100) and soft tissue (≈ +40) are about 140 HU apart, so about 9 bins, enough to show them as separate peaks;
  - with 40–60 million voxels, each bin has enough counts to give a smooth curve, whereas 1-HU bins would show the scanner's quantisation;
  - 256 bars fit the panel width;
  - each bin covers exactly 16 lookup-table entries.
- **How to read the histogram (measured on our data, 2026-11-28, padding removed):**

  | Peak or region | HU | Share of voxels |
  |---|---|---|
  | Air peak (outside the body, plus bowel/airway gas) | **−1008..−993** | 19–22 % (7 % in series-000005) |
  | Lung (no separate peak: lung tissue is spread out) | −900..−500 | 8–15 % |
  | Fat peak | **−112..−97** | the Fat range holds 16–19 % |
  | Soft-tissue peak (muscle, organs, blood) | **+16..+63** | the Soft tissue range holds 27–33 % |
  | Contrast (small shoulder, no peak) | 150..299 | 2–8 % |
  | Bone (long, low tail up to about 3000 HU) | above 300 | 1.5–4 % |

  The log scale is needed because air outnumbers bone by about 10–15×, and single bone bins by far more.
- **How the histogram is used to choose class ranges:** put class boundaries in the **valleys between peaks**, not on a peak.
  - The default Fat/Soft tissue boundary (−50/−49) lies in the valley between the fat peak (≈ −105) and the soft-tissue peak (≈ +40).
  - The Lung range starts at −900, above the air peak's upper flank.
  - If a scan's soft-tissue peak sat higher (e.g. strongly enhanced organs), you would see it on the histogram and could drag the Soft tissue / Contrast boundary above it.
  - The coloured bands show immediately which part of the curve each class covers, and where the uncovered (sigma 0) gaps are.
- **Presets** (transmittance = e^(−sigma × path length); all at global scale 1.0):

  | Preset | Visible classes, sigma per mm | Reasoning |
  |---|---|---|
  | **All tissues** | Lung 0.0001, Fat 0.0003, Soft 0.0010, Vessels 0.0040, Bone 0.0080 | the step 8a defaults |
  | **Bone only** | Bone 0.015 | without soft tissue the image is much lighter, so bone is raised: 40 mm of spine → 0.6 → 0.55, a 10 mm rib → 0.15 |
  | **Bone + vessels** | Bone 0.012, Vessels 0.008 | spine → 0.48; a 25 mm aorta → 0.20, so vessels stay visible next to bone |
  | **Lungs** | Lung 0.003 | 150 mm of lung → 0.45 → 0.64. The lung shape, with airways (below −900, sigma 0) and vessels (hidden classes) as lighter gaps |
  | **Organs / soft tissue** | Soft 0.002, Vessels 0.002 | enhanced organs and vessels absorb equally: 230 mm → 0.46 → 0.63, showing the soft-tissue silhouette and organ outlines |
  | **Reset to defaults** | the default classes, including their ranges | |

- **How to test:**
  1. Load series-000003: the histogram should show three peaks (about −1000, −105, +40) with coloured bands over the class ranges. Hovering a bar should show its HU range and count.
  2. Drag the Soft tissue range minimum to −120: an orange overlap warning with Fat appears ("Fat … wins"), and the rendering does not change in −120..−50, because Fat is listed first.
  3. Click each preset: Bone only → skeleton; Bone + vessels → skeleton and aorta; Lungs → lung shape only; Organs → soft-tissue silhouette; Reset → everything back, including edited ranges.
  4. After editing a range, a preset other than Reset should keep the edited range.
  - Verified with a throwaway program: the histogram peaks above were computed from all 4 local volumes. Each preset gives the expected sigma at −1000/−800/−100/40/200/700 HU, keeps an edited Soft tissue range (−20..149) and resets the scale to 1.0, while Reset to defaults restores −49..149.
- **Limitations:**
  - **The histogram is global:** it covers the whole volume, so organs with similar HU (liver, spleen, muscle) form one combined peak and cannot be told apart. Small structures (contrast, thin bone) show only as shoulders.
  - **Fixed resolution:** the bins are fixed at 16 HU, and class ranges are whole HU.
  - **Name-based presets:** presets find classes by name. They change only the five default classes and assume those names (names can't be edited).
  - **Reload to change data:** the CPU voxel data is freed after loading. Anything that needs the volume on the CPU again (e.g. a different histogram) requires **Load volume** again.
  - **Not tested here:** colour editing is not implemented (step 9, coloured X-ray). The GUI behaviour (plot, bands, dragging, buttons) was not checked by running the app; the build succeeded and the app starts.

#### Polish (2026-11-28)

- **Files:** `src/application.h/.cpp`, `src/graphics/transfer_function.cpp`, `README.md`, `CLAUDE.md`.
- **Histogram x-axis = the volume's own HU range:** the plot now shows only the bins from the loaded volume's lowest to highest non-padding HU, instead of the full −1024..3071 table range. The class bands and the hover tooltip use the same mapping (`x = left + (HU − rangeStart) / (rangeEnd − rangeStart) × width`), and each band is clipped to the plotted range. The labels under the plot show the plotted range.
  - **Where this helps on our data:** series-000003 acquisition 1 (−1024..1498) plots 158 of 256 bins, so its peaks are 1.6× wider; series-000004 (max 1669) plots 168 bins and series-000005 (max 2727) 234.
  - **Where it doesn't:** series-000003 acquisition 2 reaches 3071 HU (at least one voxel at the top of the 12-bit range, e.g. metal or a clipped dense object), so it still spans the full range. A single extreme voxel is enough to stretch the axis.
- **"Log scale" checkbox:** it switches between `log10(1 + count)` (default; small classes like bone stay visible next to the air peak) and the linear count (shows the true proportions: air and soft tissue dominate, and bone almost vanishes). The 16-HU bins are unchanged.
- **Brighter-contrast defaults:** all default sigma values were multiplied by **3**. The ratios between classes are unchanged, and so is the global scale (still 1.0):

  | Class | sigma (per mm) |
  |---|---|
  | Lung | 0.0003 |
  | Fat | 0.0009 |
  | Soft tissue | **0.0030** |
  | Contrast vessels | 0.012 |
  | Bone | 0.024 |

  - **Why 3×:** for transmittance 0.5 through about 230 mm of soft tissue front to back, the optical thickness must be ln 2 ≈ 0.69, so sigma = 0.69 / 230 mm ≈ **0.0030/mm**, which is 3× the old 0.0010.
  - **Resulting image:** soft tissue goes from 0.79 to **0.50** (mid grey). 40 mm of spine adds 0.96 → 0.19 next to it (dark); a 10 mm rib adds 0.24; a 25 mm aorta adds 0.30; 150 mm of lung adds only 0.045, so the lungs stay bright.
  - **Preset values:** "All tissues" now copies visibility and sigma from `defaultTissueClasses()` (keeping the current HU ranges), so the default numbers exist in only one place. The other presets keep their own values and reasoning from above.
  - **Superseded numbers:** the step 8a entry's default sigma values and its "0.79" reasoning are replaced by the values here.
- **How to test:** load series-000003 acquisition 1. The histogram axis should read −1024 … about 1503 HU, with the bands still over the right peaks and the tooltip matching the bar under the mouse. Untick **Log scale** to see linear counts. The default view should now be noticeably darker (mid-grey body, dark spine). The build succeeded and the app starts; the GUI and the image were not checked by running the app.

### Extra render mode: emission-absorption with colours (step 9)

- **Files:** `res/shaders/dicom_emission_absorption.fs` (new), `res/shaders/dicom_volume.fs`, `src/graphics/transfer_function.h/.cpp`, `src/graphics/material.h/.cpp`, `src/application.cpp`, `README.md`, `CLAUDE.md`.
- **What changed:**
  - **RGBA table:** the transfer function lookup table is now **RGBA** (`GL_RGBA32F`, 4096 texels, same `GL_NEAREST`, clamp-to-edge and `u = (HU + 1024 + 0.5) / 4096`). `rgb` is the class colour and `a` is sigma per mm.
  - **X-ray shader:** it now reads `.a` from a shared `lookupTransferFunction()`. Its image is **bit-identical** to before (verified, see How to test).
  - **New shader:** `dicom_emission_absorption.fs` has the same uniforms, AABB intersection, table lookup and ray setup in mm as the X-ray shader, but composites front to back.
  - **GUI:**
    - **Render mode** at the top of section 3: X-ray (absorption only), the default; or Emission-absorption (color, extra). Switching sets the recommended background: white for X-ray, dark grey 0.1 for emission-absorption.
    - Per-class **colour swatches** appear only in emission-absorption mode.
    - **One absorption scale per mode:** X-ray 1.0, emission-absorption 2.0.
  - **Presets:** they work in both modes and reset the current mode's scale to its default. **Reset to defaults** also restores the colours and both scales.
- **The emission-absorption model (for the presentation):**
  - **Emission is the transfer function's colour, not a light source.** There are no lights, no shading and no scattering. Each sample "glows" with the colour of its tissue class and also absorbs with that class's sigma.
  - **Opacity of one step:** `alpha = 1 − exp(−sigma × stepMm)`, which is the Beer-Lambert absorption over one step, the same physics as X-ray mode.
  - **Front-to-back compositing** along the ray, starting at the camera:
    ```
    C += (1 − A) × alpha × colour
    A += (1 − A) × alpha
    final = C + (1 − A) × background
    ```
    `A` is the opacity accumulated so far, so **`(1 − A)` is the fraction of light that still passes through everything in front of this sample**. A sample behind an almost opaque bone gets `(1 − A) ≈ 0` and contributes nothing, which is how occlusion works. The ray stops early once `A > 0.99`, since nothing behind can still be seen.
  - **Comparison with X-ray mode:**
    - X-ray **adds** `sigma × step` along the whole ray, and addition doesn't care about order. Every sample counts equally wherever it is, and a front view and a back view give the same image.
    - Emission-absorption is **depth-ordered**: what is nearer the camera hides what is behind it. That gives a 3D impression of which structure is in front, at the cost of no longer being a physically meaningful projection.
  - **Shared RGBA table:** both shaders read the same texture. X-ray uses only `.a`, so colours can never change the X-ray image.
- **Default colours** (atlas convention, readable on dark grey):

  | Class | Colour | Why |
  |---|---|---|
  | Lung | light blue (0.60, 0.75, 1.00) | air-filled, cool colour |
  | Fat | yellow (1.00, 0.85, 0.40) | the conventional colour of fat |
  | Soft tissue | light red (0.90, 0.55, 0.50) | flesh |
  | Contrast vessels | strong red (0.85, 0.10, 0.10) | blood, darker and more saturated than soft tissue so vessels stand out |
  | Bone | ivory (1.00, 0.97, 0.88) | brightest |

- **Why a separate absorption scale (2.0 for emission-absorption):** a class's opacity along a path L is `1 − exp(−sigma × scale × L)`. With the default sigma values at scale 2.0:

  | Path | Opacity |
  |---|---|
  | 40 mm of spine (0.024/mm) | 1 − e^−1.92 = **0.85, mostly opaque** |
  | a 10 mm rib | 0.38 |
  | about 100 mm of soft tissue in front of the spine (0.003/mm) | 1 − e^−0.60 = **0.45, translucent** |
  | the full 230 mm of soft tissue | 0.75 |

  At scale 1.0 the spine would reach only 0.62 opacity.
- **Shared code:** GLSL has no `#include` in our framework. The framework's macro option prepends `#define`s **before** `#version`, which GLSL rejects. So the uniforms, `intersectAABB`, `lookupTransferFunction` and the ray setup are copied verbatim into both shaders, between "SHARED CODE" markers. The new file was assembled by extracting those parts from `dicom_volume.fs`, and a diff confirmed they are identical.
- **How to test:**
  1. **X-ray identical:** load a volume in X-ray mode; it must look exactly as before.
     - Verified 2026-11-28 with a throwaway offscreen OpenGL program: a synthetic 64³ volume (soft tissue, fat shell, bone core, a contrast tube, lung pockets, air, noise) was rendered with the **old shader from `HEAD` + an R32F table** and with the **new shader + the RGBA table**. Three views (front, top, oblique) were rendered at two absorption scales, into an RGBA32F framebuffer. **All 6 images were bit-identical** (memcmp of every float).
     - The emission-absorption shader compiled and produced the expected light-red soft-tissue colour at the centre (rendered over white in that test, so not a check of the dark background).
  2. **Occlusion:** switch to Emission-absorption, click **Bone + vessels**, and rotate. Red vessels should appear in front of the ivory bone when they are nearer the camera, and be hidden behind it when they are behind.
  3. **Colour edits:** changing one class's colour swatch changes only that class's colour (and its histogram band). X-ray mode is unaffected.
  4. **Switching modes:** switching back and forth keeps the classes, ranges, presets, step size and each mode's own absorption scale. Only the background is reset to that mode's recommended colour.
- **Limitations:**
  - **No shading:** there are no normals and no light, so surfaces look flat and depth is shown only by occlusion and translucency.
  - **Colours are a visualization choice:** CT does not measure colour.
  - **Same classification limits as X-ray mode:** tissues with similar HU share a class, and there are hard class edges and thin shells at boundaries.
  - **Opaque bone vs see-through soft tissue:** with one sigma per class (shared with X-ray mode), you can't make bone fully opaque while soft tissue stays clearly see-through. Soft tissue paths are about 6× longer than bone paths, while bone's sigma is only 8× higher. Scale 2.0 is a compromise; for a clean skeleton/vessel view use the **Bone + vessels** preset, which hides soft tissue. A separate per-class opacity would remove this limit but was not added.
  - **Not checked by running the app:** the visual tests 2–4.

### GUI polish for the class demo (step 10)

- **Files:** `src/application.h`, `src/application.cpp`, `src/main.cpp`, `README.md`, `CLAUDE.md`. No changes to `res/shaders/`, `src/graphics/transfer_function.*` or `src/dicom/`.
- **What changed:**
  - **Two fixed side panels** instead of one long "Controls" window:
    - the **left panel** (380 px) holds the title "CT Volume Renderer", the frame rate, **1. Data** and **2. Slice preview**;
    - the **right panel** (420 px) holds **3. Rendering** and a **View** section, collapsed by default;
    - both are full height, pinned to the window edges and not movable.
  - **3D view between the panels:** `Application::render()` calls `glViewport` on the area between the panels every frame and sets the camera's aspect ratio to that area. The volume is therefore centred in the free space and not stretched, and window resizes are handled automatically. `onWindowSize` no longer does anything.
  - **Window:** 1600 × 900 (fits a 1920 × 1080 screen with the taskbar), titled **"CT Volume Renderer — ACG 2026-27"**. `imgui.ini` is switched off, so every team member sees the same layout.
  - **Camera buttons** in 3. Rendering:
    - **Reset camera**: the start-up view, eye (1, 1.5, 4); also resets the scroll-wheel zoom (FOV 60°);
    - **Front**: eye (0, 0, 4), the patient faces the camera;
    - **Side**: eye (4, 0, 0), the patient's left side;
    - **Top**: eye (0, 4, 0), looking down from the head with up = +Z, so the front of the patient is at the top.
    - The volume fits in −1..1, so distance 4 at 60° frames it with margin.
  - **Consistent messages:** `showError` (red) and `showWarning` (orange) are used for every status line. Errors stay next to the control they belong to.
  - **Tooltips** on: render mode, camera buttons, presets (one per button), class range, sigma, absorption scale, step size, Log scale, the 2D window, folder path, acquisition, Load volume and padding.
  - **Shorter labels and alignment:**
    - every widget ends 150 px before the panel edge, so labels form one column;
    - long info lines wrap;
    - "Window center (HU, 2D only)" became "Window center" with a tooltip, and the unit moved into the value ("40 HU");
    - the loaded-volume summary sits under its own separator.
- **Moved or removed framework controls:**

  | Old control | What it did | Now |
  |---|---|---|
  | Debugger → Mouse pos / Mouse down | printed the cursor position and the held mouse buttons | removed (debug output) |
  | Debugger → View wireframe | draws the edges of the proxy cube | View → **Show bounding box** |
  | Debugger → View grid | floor grid | View → **Show grid** |
  | Scene → Ambient light | colour used only by the framework's `StandardMaterial`; no scene node uses it, so it **had no effect** | removed from the GUI (the member stays because `StandardMaterial` still reads it) |
  | Scene → Background color | colour the rays end on | View → **Background** |
  | Scene → Camera (Eye / Center / Up / FOV / Near / Far) | raw camera numbers | replaced by Reset camera / Front / Side / Top |
  | Scene → Volume Node → Model (position / rotation / scale) | edited the volume's model matrix | removed: **it was harmful**, because changing the scale there would desynchronise the model matrix from the local-to-mm matrix L (step 6) and silently break the mm units |
  | Scene → Volume Node → Material | status text only | removed (the panels show the same information) |

- **Why:** for the demo the window should look like a small medical viewer: data on the left, rendering on the right, the image in the middle, and no lab-framework leftovers. One long panel didn't fit 900 px of height once a volume was loaded (estimated ≈ 1000 px), and it covered part of the image.
- **Screenshots** (to be added by the team):
  - before: `docs/screenshots/gui_before.png`
  - after, X-ray mode: `docs/screenshots/gui_after_xray.png`
  - after, emission-absorption mode: `docs/screenshots/gui_after_emission.png`
- **How to test:**
  1. Start the app on a 1920 × 1080 screen: two panels and the grid in the middle; the title bar reads "CT Volume Renderer — ACG 2026-27".
  2. Load series-000003. With 1. Data, 2. Slice preview and 3. Rendering open (View collapsed), **neither panel should need scrolling**. My estimates are left ≈ 520 px and right ≈ 460 px of the 900 px height; please confirm.
  3. The volume should be centred between the panels and not stretched. Resize the window: it stays centred and in proportion.
  4. Click Front, Side and Top, then Reset camera (also after zooming with the scroll wheel).
  5. Hover the controls listed above for their tooltips.
  6. Trigger an error (e.g. Inspect a wrong path): red text under the button. An overlapping range gives an orange warning.
  7. In View: Background, Show grid and Show bounding box work.
- **Limitations:**
  - **Fixed panel widths:** on a window narrower than about 1000 px the 3D area becomes very small (its width is never less than 1 px).
  - **Not visually checked:** the layout, the fit without scrolling and the em dash in the title were not checked on screen (build succeeded, app starts, and the window title was read back from the running process).

### Pre-demo hardening (step 11)

- **Files:** `src/application.h`, `src/application.cpp`, `CMakeLists.txt`, `.gitignore`, `CLAUDE.md`, `docs/Copilot_Code_Audit.md`. No changes to `res/shaders/`, `src/dicom/` or `transfer_function.*`.
- **What changed:**
  1. **Sliders are clamped:** sigma, Absorption scale and Step size now use `ImGuiSliderFlags_AlwaysClamp`, so Ctrl+click typing can't go outside their ranges. The **Step size minimum is now 0.2 mm** (was 0.05 mm), and the default step after **Load volume** (half the smallest voxel spacing) is also kept at 0.2 mm or more. That only affects scans finer than 0.4 mm; ours give 0.35–0.45 mm.
  2. **Pasted paths:** `Application::inspectFolder` trims spaces, tabs, newlines and **quotes** from the ends of the typed path, and builds the `std::filesystem::path` from **UTF-8**.
  3. **Comments and dead code:**
     - fixed the wrong comment on `glEnable(GL_CULL_FACE)` (it draws only front faces, not both sides) and the outdated histogram comment (log *or* linear, air ≈ 10–15× bone on our data);
     - removed the unused global `render_wireframe`;
     - `window_width/window_height` became locals of `init` (only used there);
     - added short comments to `inspectFolder` and `loadPreviewSlice`.
  4. **Docs and config:**
     - `CLAUDE.md`: `sigmaForHu` → `lookupTransferFunction(hu).a × u_global_absorption_scale`;
     - the audit doc got the line "Status: all cleanup steps done (see CLAUDE.md)";
     - `.gitignore` lost the VDB-era entries `res/volumes*` and `res/3D textures/*`;
     - `CMakeLists.txt` lost the two Xcode scheme properties (Mac isn't supported).
- **Why:** the final review found three ways the live demo could fail.
  - **Too-small steps can crash the app:** at 0.05 mm a ray through 460 mm takes about 9 000 samples. In X-ray mode the 1 % early stop rarely triggers (soft tissue alone gives optical thickness ≈ 0.7). One frame on a laptop GPU could take seconds, and Windows resets the GPU driver after 2 s (TDR), losing the OpenGL context.
  - **Ctrl+click could type anything:** in ImGui, Ctrl+click on a slider lets you type any value unless `AlwaysClamp` is set. A negative sigma brightens X-ray pixels above the background, and a zero step hits the same performance problem.
  - **Pasted paths could fail:** Windows Explorer's "Copy as path" adds quotes. ImGui returns UTF-8 text, but `std::filesystem::path(const char*)` on Windows reads it in the ANSI code page, so folders with accents were not found.
- **How to test:**
  - **Step slider limits:** drag Step size fully left and right; it stops at 0.20 mm and 5.00 mm.
  - **Ctrl+click clamping:** Ctrl+click Step size and type `0.01` → it becomes 0.20. Ctrl+click a class's sigma and type `-1` or `1` → it becomes 0.0001 or 0.0500. Ctrl+click Absorption scale and type `100` → it becomes 10.00.
  - **Quoted path:** in Explorer, Shift+right-click the DICOM folder → "Copy as path", paste it into Folder path (with the quotes) and click Inspect. It should work like the unquoted path. Leading or trailing spaces should not matter either.
  - **Accented folder (optional):** copy a series into a folder with an accent in its name (e.g. `res/DICOM/Médica`), then Inspect it.
  - **Verified 2026-11-28:**
    - the build succeeded with no warnings in our code, and the app starts with both shaders compiled;
    - a throwaway program ran the same clean-up on a quoted path, a path with spaces and a newline, a plain path, a real folder named `Médica` (plain and quoted), `""` and blanks. All folders were found, and `""`/blanks became empty (which shows "Enter a folder path…");
    - the old `char*` conversion did **not** find the accented folder, confirming the bug.
- **Limitations:**
  - The 0.2 mm minimum is a safety margin, not a measured limit: frame times were not measured.
  - Esc still quits the app immediately (see the final review).
  - Paths with quotes *inside* the folder name would lose them (Windows does not allow `"` in file names, so this cannot happen there).

### Architecture overview for the presentation

- **Files:** `docs/Architecture.md` (new), `Agent_Timeline.md`. No code changes.
- **What changed:** added a 15-minute overview of the final program for classmates who know OpenGL but not our code. It covers:
  - what the program does, with the X-ray and emission-absorption screenshots;
  - a Mermaid pipeline diagram;
  - one section per stage (inspect/group/sort, decode to HU, assemble, histogram, GPU texture and geometry, transfer function table, ray marching, GUI), each with its key concept, file/function and formula;
  - the design decisions with their reasons;
  - the limitations collected from this timeline;
  - likely teacher questions with short answers;
  - build/run pointers.
- **Why:** the timeline is a chronological change log, so it's long and step by step. For the presentation we need one short document that explains the *final* design in pipeline order.
- **How to test:** open `docs/Architecture.md` on GitHub. The Mermaid diagram and both screenshots should render. The function names, defaults and formulas match the code as of commit `c11fb7d`.
- **Limitations:** the document describes the code at this commit. If the code changes, update it together with this timeline.
- **Refinement (2026-11-28):** corrected and clarified `docs/Architecture.md`: the X-ray front view is the mirror image of the back view; both effects of the +0.5 texel offset (rounding instead of truncating, no texel-boundary ambiguity); physical units remove only *artificial* dependences and the step size affects only sampling accuracy; a new question on why emission-absorption needs no light sources; and the term DRR (digitally reconstructed radiograph) for X-ray mode.

### macOS OpenGL core-profile support (untested on a Mac)

- **Files:** `src/main.cpp`, `src/framework/utils.cpp`, `src/framework/utils.h`, `CMakeLists.txt`, `README.md`, `docs/Architecture.md`, `CLAUDE.md`, `Agent_Timeline.md`.
- **What changed:**
  - `main()` now requests an **OpenGL 4.1 core, forward-compatible** context (`GLFW_CONTEXT_VERSION_MAJOR/MINOR` 4/1, `GLFW_OPENGL_PROFILE = GLFW_OPENGL_CORE_PROFILE`, `GLFW_OPENGL_FORWARD_COMPAT = GL_TRUE`). It used to ask for 3.3 with no profile.
  - `glewExperimental = GL_TRUE` is set before `glewInit()`, and any pending GL errors are cleared right after it.
  - Removed the unused `getPath()` (and its CoreFoundation / `getcwd` includes) from `utils.cpp`/`utils.h`.
  - `CMakeLists.txt` defines `GL_SILENCE_DEPRECATION` on Apple only.
  - README: new section "macOS (Apple Silicon or Intel), untested" with build steps, notes and a request to report the result. `docs/Architecture.md` (sections 5 and 7) and `CLAUDE.md` now say: Windows tested, macOS expected to work but untested.
- **Why:**
  - **Core vs. compatibility profile:** without a profile hint, macOS creates a legacy OpenGL 2.1 context, where `#version 330 core` shaders do not compile. macOS only gives a modern context (4.1, its maximum) when you ask for core + forward-compatible. Core profile also removes the old fixed-function API; our rendering already uses only VAOs/VBOs and shaders, so nothing else had to change.
  - **Why 4.1 and not 3.3:** the framework's built-in shaders in `shader.cpp` (e.g. the floor grid) are `#version 410 core`. A 3.3 context is not required to compile them. On Windows, the first try with 3.3 got exactly "3.3.0" from the Intel driver, which happened to accept 410 anyway; asking for 4.1 removes that reliance on driver leniency.
  - **glewExperimental:** makes GLEW load all function pointers in a core context. `glewInit` can leave a harmless error flag (old-style extension query), which the framework's `assert(glGetError() == GL_NO_ERROR)` calls would otherwise catch later in Debug.
  - **getPath():** on macOS it `chdir`s into the app bundle's Resources folder, which would break our relative `res/...` paths. It was never called; deleting it removes the trap.
  - **Retina** was already correct: `render()` computes the 3D viewport from the framebuffer size (`DisplaySize * DisplayFramebufferScale`), not the window size.
- **How to test:**
  - Windows: build Debug and start `build\Debug\ACG.exe` from the repo root. The console prints `OpenGL version supported 4.1.0 ...` (or newer), both volume shaders load without compile errors, no assert fires. Load a series and check X-ray and emission-absorption modes and the grid look as before.
  - macOS: follow the README section and report the result to the group.
- **Verified 2026-11-28 (Windows, Intel Graphics, driver 32.0.101.8356):** the Debug build succeeded with no new warnings in the edited files; the app started with a 4.1.0 core context, loaded `cube.obj` and both volume shaders, compiled the grid shader without errors and kept running with no asserts. Loading a series and rendering it was **not** re-checked interactively in this step.
- **Limitations:**
  - **Not tested on a Mac.** Possible issues listed in the README: Retina fonts slightly soft; if the GPU cannot linearly filter the `GL_R32F` 3D texture, the volume looks blocky (fallback would be `GL_R16F`, about ±1 HU).
  - Some unused framework default shaders in `shader.cpp` (`texture`, `screen`, `textured_quad`, `linear_depth`) still call `texture2D()`, which a strict core-profile compiler rejects. They are not reachable from our code; don't start using them without changing `texture2D` to `texture`.
  - A GPU/driver without OpenGL 4.1 can no longer create the window (all GPUs since about 2010 support it).
