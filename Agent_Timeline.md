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
