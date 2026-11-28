# Copilot Code Audit

- **Date:** 2026-11-28
- **Scope:** Review-only audit (no files were changed) of the DICOM code implemented by another AI tool on 2026-11-26: DICOM reading, folder/series grouping, slice decoding, volume assembly, GPU upload, the DICOM shader and material switching.
- The agreed cleanup order is listed in `CLAUDE.md`. It differs slightly from the "Recommended order of fixes" at the end of this report.
- **Status: all cleanup steps done (see CLAUDE.md).**

---

# Audit of the DICOM pipeline (review only, no files changed)

The DICOM handling is basically correct: rescale, sign handling, Bits Stored, MONOCHROME1, slice ordering and spacing all follow the standard. The real problems are elsewhere:
- **One correctness bug matters for the project design:** the shader adds up absorption in the cube's own (local) units instead of millimetres.
- **One possible bug in the padding handling:** the Pixel Padding Value may be read as unsigned on your data. I could not test this.
- **Most of the rest is over-engineering:** roughly half of `dicom_metadata_reader.cpp` exists only for the text report.

I wanted to check the padding question on your data with the command-line tool, but it isn't built in `build/Debug`. I didn't build it, because building writes files.

## 1. Correctness

| # | Where | Verdict | Details / fix |
|---|---|---|---|
| 1.1 | `res/shaders/dicom_volume.fs:57-68`, `application.cpp:318-323` | **Bug (important)** | The ray steps through the cube in local coordinates (−1…1 on every axis). The model matrix stretches each axis by a different amount, so one local step is a different physical length depending on the ray direction. Beer-Lambert needs `sigma × distance in mm`. Your test data is nearly a cube (~358×358×355 mm), so it looks fine. A thin slab of 50 slices, though, would absorb as much as a full torso when seen through its thin side. This also means the transfer function's sigma values have no physical unit. **Fix:** pass a `mat3 u_local_to_mm` (the three axis vectors in mm, halved) and use `stepMm = stepSize * length(u_local_to_mm * rayDir)`. Define sigma per mm (or per cm). This must be done before the transfer function. |
| 1.2 | `dicom_metadata_reader.cpp:771, 826-832` | **Possible bug, check on your data** | The padding value is compared with the stored pixel value, which is correct per the standard. However, in Implicit-VR files the tag (0028,0120) has the ambiguous type "US or SS". If GDCM reads it as unsigned, a padding value of −2000 arrives as 63536. The padding mask then silently stays empty. **Fix (1 line):** `if (pixelRepresentation == 1 && v > 32767) v -= 65536;`. |
| 1.3 | `dicom_volume.fs:65-67`, `application.cpp:580` | Minor | The CT values are filtered with `GL_LINEAR` but the padding mask with `GL_NEAREST`. Samples at the edge of the padding therefore blend the padding value (about −3000 HU) into real voxels, which can leave a faint halo. **Simpler fix that also removes code:** on the CPU, replace padding voxels with air (−1000 HU) and delete the padding texture, its uniform and the shader branch entirely. Limitation to document: padding can no longer be told apart from air, which doesn't matter for absorption rendering. |
| 1.4 | `material.cpp:131-141`, `application.cpp:362` | Minor | The 3D view copies the window center/width once, when you click **Render CT volume**. **Apply window** afterwards only updates the 2D preview. `loadDicomPreviewSlice` (`:433`) also overwrites the user's window every time the slice slider moves. Both go away once the transfer function replaces windowing in 3D. |
| 1.5 | `application.cpp:548-553` | Minor | If an old OpenGL error is pending, the upload refuses to run and shows a message. The next click works, because `glGetError` clears one error each time it is called. That is confusing. **Fix:** clear all pending errors in a loop, then upload and check once afterwards. |
| 1.6 | `material.cpp:61-77` (no cull setting) | Limitation | Back-face culling is on, so when the camera moves inside the cube the volume disappears. The shader already handles a camera inside (`max(hit.x, 0)`). Drawing back faces instead (`glCullFace(GL_FRONT)` during the volume draw) would fix it. Low priority; document it. |
| 1.7 | `decodeMonochromeSlice:714-718` | Cosmetic | The error message always says "Only 8-bit or 16-bit", even when the real problem is invalid Bits Stored or High Bit. |

**Checked and correct:**
- **Rescale** (`:759-834`): GDCM's slope and intercept are applied to the stored value. Values are stored as float HU.
- **Signed/unsigned, Bits Stored, High Bit** (`:802-824`): the code masks the stored bits, shifts by the lowest stored bit and sign-extends signed values correctly.
- **MONOCHROME1**: only the 2D preview inverts it (`application.cpp:466`). HU values don't depend on the photometric interpretation, so ignoring it in 3D is correct.
- **Slice ordering** (`summarizeAcquisition:436-458`): slices are sorted by Image Position projected onto the normal of a reference slice. Instance numbers and file names are not used.
- **Slice spacing** comes from the positions: the step vector is the average of position differences, and every step is checked against it (`:537-569`). Slice Thickness is correctly ignored. Irregular series are refused with a visible error.
- **Pixel Spacing order**: the first value is the row spacing. `application.cpp:265-280` correctly puts the column spacing along the row direction (x) and the row spacing along the column direction (y). The variable names are just confusing (see 4.5).
- **Model matrix and patient-to-world rotation**: both have a positive determinant, because slices are sorted along +normal. Nothing is mirrored and culling is not inverted.
- **Texture lifetime**: textures are released on every source change, and in `~Application`, which runs before `glfwDestroyWindow` (`main.cpp`), so the GL context is still alive.
- **`GL_UNPACK_ALIGNMENT`**: it is set to 1 around the uploads and restored to 4. It is only strictly needed for the R8 mask when the width is not a multiple of 4, and it does no harm.
- **Error checks**: allocation failures, GPU size limits and `GL_OUT_OF_MEMORY` are all reported visibly. Nothing is downsampled silently.

## 2. Removing the VDB bunny path

The repo has no OpenVDB dependency. It uses **easyVDB**, a small reader included as a git submodule.

**Can be removed:**
- **`material.h`:** the `#include <openvdbReader.h>`, `<grid.h>` and `<accessor.h>` lines, plus the `vdbShader`, `shader_index`, `step_size`, `scat_coeff` and `g` members, `loadVDB`, `estimate3DTexture` and `useVdbVolume`.
- **`material.cpp`:**
  - the VDB constructor lines (13-16) and `loadVDB`/`estimate3DTexture` (151-269, which also leak a `Texture` on every pass of the loop);
  - the shader combo box and the emission/scattering sliders (82-128);
  - the uniforms `u_scat_coeff`, `u_emission_color` and `u_g`, the `else` branch at 55, and **line 58, `light_list[0]->setUniforms`**. Line 58 must be removed together with the Light node, otherwise the app crashes.
- **Shaders:** `homogeneous.fs`, `heterogeneous.fs`, `emissionabsorption.fs`, `scattering.fs`. The later emission-absorption mode will be new code inside the DICOM shader; the lab version stays readable in git history.
- **`application.cpp/.h`:**
  - `switchToVdbVolume`, `vdbBackgroundColor`, the **Use VDB bunny** button (260-262) and the help text at 383;
  - the background save/restore (338-339, 522). Instead, set a white background once in `init`;
  - the Light node (49-51), which is just a sphere in the scene once VDB is gone.
- **`CMakeLists.txt`:** `add_subdirectory(libraries/easyVDB)` and its link line. Also the easyVDB entry in `.gitmodules`, and the local `res/3D textures/`.

**Must keep** (the DICOM path uses these):
- `VolumeMaterial::render` and `setUniforms`, including the camera position in local coordinates and `u_aabb_min/max`;
- `res/meshes/cube.obj`, `basic.vs`, the framework classes `Shader`/`Mesh`/`Camera`/`SceneNode`, and `Application::background_color`.

**One thing to add:** with `dicomMode` gone, the volume node needs a "nothing loaded yet" state. Skip drawing it while its texture is 0.

The DICOM path does not use the `Light` class or `Texture::create3D`. Leave those framework files alone; only the scene node goes.

## 3. Over-engineering

| Item | Where | Proposal | Lost for the presentation? |
|---|---|---|---|
| Text report | `writeReport`, `writeAcquisitionGroup`, the "purpose" strings in `metadataFields` (~400 lines) | Delete | No. The in-app panel shows the same geometry. |
| CLI tool with 4 modes | `tools/dicom_metadata_report.cpp`, the `DICOMMetadataReport` and `dicom_metadata` targets | Delete the tool, and compile `src/dicom/` directly into `ACG` | No. You only lose testing without the GUI. The README section shrinks. |
| Generic tag map | `SliceMetadata::values` (a map from strings like `"32:50"` to values), `valueFor`, `tagKey` | A plain struct with the ~10 fields actually used | No. The code gets much easier to explain. |
| Second geometry check during assembly | `assembleVolume:960-998` re-checks orientation, spacing and grid position that inspection already checked | Delete; `DicomSlicePixels` then no longer needs geometry fields | No. Inspection already rejects bad series. |
| Overflow and `max_size` checks | `decodeMonochromeSlice:732-744`, `assembleVolume:889-911` | Delete. They can't trigger on 64-bit; keep the `bad_alloc` catch and the GPU size check. | No. |
| 5-step workflow | Inspect → Assemble → Upload → Render (`renderGUI`) | **Inspect** + acquisition combo + one **Load volume** button (assemble, upload and display). Keep the combo: series-000003 has 2 acquisitions. | No. Errors are still shown at whatever step fails. |
| Memory estimates shown 3 times | `application.cpp:178-182, 238-244, 256` | Show one line after loading | No. |
| Exact DICOM VOI formula with −0.5 terms | `updateDicomPreviewTexture:454-465`, `windowValue` in the shader | Simple linear `(v − (c − w/2)) / w`, clamped to 0–1. The shader copy disappears with the transfer function. | No. |
| Temporal-position grouping | `acquisitionGroupKey` | **Keep.** It's cheap and prevents mixing time points. | Yes, it's a good correctness point to explain. |
| 2D slice preview | `loadDicomPreviewSlice`, `updateDicomPreviewTexture` | **Keep.** | Yes. It shows that HU decoding works and lets you explain windowing. |
| CPU copy kept after upload | `dicomVolume` (~370 MB for 512²×284) | Optional: free it after upload once the one-button workflow exists | No. |

## 4. Cleanup

1. **`renderGUI` is about 300 lines** and mixes GUI with processing. Extract:
   - `buildVolumeModelMatrix(const DicomVolume&)` (lines 265-335), a pure function;
   - `resetDicomVolume()` for the 4 reset lines that are repeated 4 times (109-112, 118-121, 151-154, 196-199);
   - `loadSelectedVolume()` for the button.
2. **Duplicated code in `dicom_metadata_reader.cpp`:**
   - the slice normal (a cross product) is computed in 4 places (183, 222, 445, plus the `sliceCoordinate` logic); use one `sliceNormal()` helper;
   - the folder scan exists twice (`inspectFolder` and `writeReport`), and so does the group key (`acquisitionGroupKey` and lines 1131-1135);
   - sorting and gap statistics appear twice (`writeAcquisitionGroup` and `summarizeAcquisition`).

   Deleting the report removes most of this.
3. **Hand-written vector lengths** appear 5 times (`application.cpp:218, 283-294`, the CLI). Use `glm::length(glm::dvec3)`.
4. **Too many state flags:** `dicomFolderLoaded`, `dicomSliceReady`, `dicomVolumeReady`, `dicomVolumeUploaded` and the two preview indices. They shrink with the one-button workflow.
5. **Naming:**
   - `DicomMetadataReader` also decodes pixels and assembles the volume; rename it to `DicomLoader`;
   - `columnVector`/`rowVector` in the model matrix are the x/y axes, so call them `xAxisMm`, `yAxisMm`, `zAxisMm`;
   - the same texture is `dicomVolumeTexture` in the application and `dicomIntensityTexture` in the material; pick one name;
   - add a comment on `rowSpacingMm` saying it is the spacing *between rows*, i.e. along y.
6. **Dead code (framework, low priority):**
   - the unused `count`/`ss` in the Scene GUI (`application.cpp:399-402`). Nodes with the same name also share an ImGui ID;
   - the "T released" print in `onKeyUp`, the commented-out example node, the empty `shutdown()`;
   - `Application::instance = new Application()` in `main.cpp`, which creates an unused second Application.

## Recommended order of fixes

Each step is one feature and should compile on its own. Steps that touch several files will get a plan for your approval first, as `CLAUDE.md` requires.

1. **Remove the VDB path** (section 2). This removes the most code, so later steps touch less.
2. **Remove the report and the CLI tool**, and compile `src/dicom/` into `ACG`. Update `CMakeLists.txt` and the README.
3. *(Added 2026-11-28, after the audit.)* **Make the repository buildable from a fresh clone:** glfw, glew, glm and imgui are ignored by git and are not real submodules; propose the simplest way (e.g. vcpkg, like GDCM).
4. **Simplify the reader:** plain `SliceMetadata` struct, one `sliceNormal()` helper, drop the second geometry check and the overflow checks.
5. **Padding:** fix the US/SS sign issue (1.2), replace padding with air on the CPU, and delete the mask texture (1.3).
6. **Physical units in the shader** (1.1): step length in mm, sigma per mm. This must come before the transfer function.
7. **GUI:** one **Load volume** button, extract `buildVolumeModelMatrix` and `resetDicomVolume`, show one memory line, clear GL errors before upload (1.5).
8. **Transfer function** (the main feature): tissue-class list → 1D lookup texture → shader, with visibility toggles.
9. Optional: back-face rendering so the camera can go inside the volume (1.6), the naming cleanups (4.5), then the emission-absorption mode.
