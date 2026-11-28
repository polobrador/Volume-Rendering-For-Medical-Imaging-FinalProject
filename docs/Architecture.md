# Architecture overview — CT Volume Renderer

*Advanced Computer Graphics, group project, 2026-27. For classmates who know OpenGL but not our code (about 15 minutes to read).*

## 1. What the program does

The program loads a CT scan (a folder of DICOM files), turns it into a 3D grid of Hounsfield units (HU), and renders it with **direct volume rendering**: rays are marched through a 3D texture on the GPU. A **transfer function** made of five tissue classes (lung, fat, soft tissue, contrast vessels, bone) decides how strongly each HU value absorbs, so structures can be isolated by hiding classes. The main mode, agreed with our teacher, is an **X-ray (absorption-only)** projection; in medical imaging an X-ray-like rendering computed from a CT volume is called a **DRR (digitally reconstructed radiograph)**. An extra **emission-absorption** mode gives every class a colour and composites front to back, so nearer structures hide farther ones.

| X-ray mode (main) | Emission-absorption mode (extra) |
|---|---|
| ![X-ray mode](screenshots/gui_after_xray.png) | ![Emission-absorption mode](screenshots/gui_after_emission.png) |

## 2. Pipeline

```mermaid
flowchart TD
    A[DICOM folder] --> B["Inspect: read headers,<br/>group into acquisitions,<br/>sort along slice normal"]
    B --> C["Decode each slice to HU<br/>HU = stored × slope + intercept<br/>padding → air (−1000 HU)"]
    C --> D["Assemble CPU volume<br/>(column, row, slice) float array"]
    D --> E["HU histogram<br/>256 bins × 16 HU<br/>(then CPU copy is freed)"]
    D --> F["GPU 3D texture<br/>GL_R32F, GL_LINEAR"]
    G["Tissue classes<br/>(GUI)"] --> H["Transfer function LUT<br/>1D GL_RGBA32F, 4096 texels<br/>rgb = colour, a = σ per mm"]
    F --> I{"Ray marching<br/>in mm"}
    H --> I
    I -->|X-ray| J["background × exp(−Σ σ·Δs)"]
    I -->|Emission-absorption| K["front-to-back compositing"]
    J --> L[Screen]
    K --> L
```

All steps up to the GPU upload run once per **Load volume**. Ray marching runs every frame. Changing a tissue class only rebuilds the small 1D table.

## 3. Stages

### 3.1 Inspect, group and sort
- **What:** scan the folder recursively and read only the header tags (no pixels) of each file into a `SliceHeader`. Keep CT files only.
- **Concept:** one DICOM *series* can contain several scans. Slices are grouped by **Series Instance UID + Acquisition Number + Temporal Position**; our `series-000003` holds two acquisitions (217 and 284 slices). File names and Instance Numbers are **not** used for the order. Slices are sorted by their position projected onto the slice normal:

  ```
  normal = rowDirection × columnDirection            (from Image Orientation, 0020,0037)
  sliceCoordinate = dot(imagePosition, normal)        (Image Position, 0020,0032)
  ```
- **Spacing:** slice spacing comes from these positions, not from the Slice Thickness tag. The average 3D step between consecutive slices becomes the volume's z axis. An acquisition is accepted only if every slice has the same size, orientation and pixel spacing, the steps are regular (within 1 %), and there are no duplicate positions or multi-frame files.
- **Code:** `src/dicom/dicom_loader.cpp`: `DicomLoader::inspectFolder`, `readSlice`, `sliceNormal`, `summarizeAcquisition`.

### 3.2 Decode to HU
- **What:** GDCM decompresses the pixels of one slice. We keep the *Bits Stored* bits, sign-extend signed pixels and convert to Hounsfield units:

  ```
  HU = storedValue × RescaleSlope + RescaleIntercept      (0028,1053 / 0028,1052)
  ```
- **Padding:** the scanner reconstructs a **circle**, but images are square. The corners outside the circle hold a *Pixel Padding Value* (in our data −3024 HU). We replace those pixels with **air, −1000 HU**, so they don't absorb (about 22 % of all voxels, ≈ 1 − π/4).
- **Code:** `DicomLoader::decodeMonochromeSlice` (`dicom_loader.cpp`); constant `kAirHu` (`dicom_loader.h`). The 2D slice preview uses the same function, so 2D and 3D agree.

### 3.3 Assemble the CPU volume
- **What:** decode the sorted slices and append them into one `float` array (column fastest, then row, then slice), together with the spacing, orientation and slice-step vector.
- **Code:** `DicomLoader::assembleVolume`; called from `Application::loadSelectedVolume` (`src/application.cpp`), which runs assemble → upload → display behind the single **Load volume** button.

### 3.4 HU histogram
- **What:** count the voxels in 256 bins of 16 HU (−1024…3071), with padding removed from the air bin. Shown with a log (or linear) scale; the visible classes are drawn as coloured bands.
- **Concept:** class boundaries belong in the **valleys** between peaks. On our data: air ≈ −1000, fat ≈ −105, soft tissue ≈ +40; contrast and bone are small shoulders.
- **Code:** `computeHuHistogram` (`src/graphics/transfer_function.cpp`), `Application::renderHuHistogram`. After this, the CPU copy of the voxels is freed; the GPU keeps its own copy.

### 3.5 GPU 3D texture and geometry
- **What:** upload the volume as one `GL_R32F` 3D texture with `GL_LINEAR` (trilinear) filtering. The volume is drawn as a proxy cube (−1..1) whose **model matrix** places it in the scene from the DICOM geometry: orientation, spacing, slice step, and a rotation from patient space (LPS) to our Y-up scene.
- **Concept, local-to-mm matrix L:** the cube is −1..1 on every axis, but the real volume is not a cube (e.g. 462 × 462 × 710 mm, voxels 0.9 × 0.9 × 2.5 mm). `L` has the volume's three half edge vectors in mm as columns. The model matrix and `L` are built from the **same** vectors, so they can't disagree.
- **Code:** `Application::uploadDicomVolumeTexture`; `buildVolumeModelMatrix` (`application.cpp`).

### 3.6 Transfer function lookup table
- **What:** the five tissue classes (name, HU range, colour, σ per mm, visible) are turned on the CPU into a table with **one entry per HU** from −1024 to 3071 (4096 entries): `rgb` = class colour, `a` = σ. The table is uploaded as a 1D `GL_RGBA32F` texture with `GL_NEAREST` and clamp-to-edge, and rebuilt only when a class changes.
- **Concept, HU → texture coordinate:**

  ```
  u = (HU − (−1024) + 0.5) / 4096
  ```
  Texel *i* covers `[i, i+1) / 4096`, so the `+0.5` puts each whole HU on its texel's centre; with `GL_NEAREST` this rounds HU to the nearest integer. A hidden class writes σ = 0 (**structure isolation**). If ranges overlap, the first visible class in the list wins.
- **Default classes and defaults:**

  | Class | HU range | σ (per mm) |
  |---|---|---|
  | Lung | −900..−500 | 0.0003 |
  | Fat | −150..−50 | 0.0009 |
  | Soft tissue | −49..149 | 0.0030 |
  | Contrast vessels | 150..299 | 0.012 |
  | Bone | 300..3071 | 0.024 |

  Air and −499..−151 get σ 0. Soft tissue is chosen so that about 230 mm front to back gives transmittance ≈ 0.5.
- **Code:** `TissueClass`, `defaultTissueClasses`, `buildLookupTable`, `applyPreset` (`transfer_function.cpp`); `VolumeMaterial::uploadTransferFunction` (`src/graphics/material.cpp`).

### 3.7 Ray marching (both modes)
- **Ray setup:** for each pixel of the cube we get a ray in the cube's local space, intersect it with the box, and step **a fixed distance in millimetres**:

  ```
  mmPerLocalUnit = length(L · rayDirLocal)
  stepLocal      = stepMm / mmPerLocalUnit
  ```
- **Each sample:** read HU (trilinear) → look up the transfer function → σ = `lut.a × absorptionScale`. Interpolating HU first and classifying afterwards is **post-classification**.
- **X-ray mode** (`res/shaders/dicom_volume.fs`), **Beer-Lambert:**

  ```
  opticalThickness = Σ σ(HU) × stepMm
  pixel            = background × exp(−opticalThickness)
  ```
  White background ("film"); stops once less than 1 % of the light is left.
- **Emission-absorption mode** (`res/shaders/dicom_emission_absorption.fs`), **front-to-back compositing:**

  ```
  alpha = 1 − exp(−σ × stepMm)
  C    += (1 − A) × alpha × colour
  A    += (1 − A) × alpha
  final = C + (1 − A) × background
  ```
  `(1 − A)` is the light still passing through everything in front, so a sample behind an opaque bone contributes almost nothing. Stops at A > 0.99. Dark grey background.
- **Code:** `VolumeMaterial::setUniforms` / `render` (picks the shader by `renderMode`). Defaults: absorption scale 1.0 (X-ray) / 2.0 (emission-absorption); step = half the smallest voxel spacing (at least 0.2 mm).

### 3.8 GUI
Two fixed panels: on the left **1. Data** and **2. Slice preview**; on the right **3. Rendering** (render mode, camera buttons, histogram, presets, classes, absorption scale, step) and **View**. The 3D view is rendered only between them (`glViewport` + camera aspect ratio every frame). Code: `Application::renderGUI` and the `render…Section` functions in `application.cpp`.

## 4. Design decisions and simplifications

Our rule was **simplicity first**: every team member must be able to explain every part.

| Decision | Reason |
|---|---|
| **Tissue classes** (5 HU ranges with σ) instead of a free-form transfer-function editor | Easy to explain and to use; classes map directly to anatomy; presets are one click. |
| **Absorption-only X-ray as the main mode** | Agreed with the teacher; physically meaningful (Beer-Lambert), no lighting model needed. |
| **Padding stored as air** (−1000 HU) instead of a separate mask texture | One rule, no extra texture or shader branch; air already has σ = 0. |
| **Post-classification** (interpolate HU, then look up) | One lookup per sample; changing the transfer function never needs the 3D texture to be rebuilt. |
| **1D lookup table, `GL_NEAREST`** | One texture fetch instead of a loop over classes; NEAREST gives exactly the class value with sharp edges (1 texel per HU, so linear filtering would add almost nothing). |
| **Physical units (mm, σ per mm)** | The image no longer has an *artificial* dependence on voxel shape, volume proportions or ray direction (it changes with direction only because the anatomy does). The step size affects only sampling accuracy, not the overall brightness. |
| **Two shader files** with a small duplicated ray setup | GLSL has no `#include` in the framework, and its macro option puts `#define` before `#version`. ~30 duplicated lines, marked "SHARED CODE", are simpler than changing the shader loader. |
| **One Load volume button, no threading** | One function, easy to follow. The UI freezes for a few seconds while loading, which we accept. |
| **CPU copy freed after the histogram** | Saves ~220–300 MiB; nothing else needs it (the preview decodes its own slices). |
| **vcpkg manifest (`vcpkg.json`) for all libraries** | One mechanism for every dependency (GDCM included), pinned versions, a fresh clone builds with one command. Submodules or copied sources would need two mechanisms or bloat the repository. |
| **Geometry validated once, at inspection** | One place for all checks; assembly only stacks slices. |

## 5. Limitations

- **Classification:** organs with similar HU share a class: liver, spleen, kidney and muscle are all "soft tissue". Enhanced organs (~100–150 HU) and contrast vessels overlap, so the 150 HU boundary is approximate.
- **Class edges:** hard class edges can show **banding**. Trilinear interpolation between very different tissues (e.g. bone next to fat) passes through intermediate HU and can create a **thin shell** of another class.
- **Histogram:** it is global for the whole volume; small structures show only as shoulders.
- **Emission-absorption mode:** no shading, so surfaces look flat. One σ per class is shared with X-ray mode, so bone can't be fully opaque while soft tissue stays clearly see-through; use the Bone + vessels preset.
- **Units:** σ values are chosen for visibility, not physical accuracy (bone is 8× soft tissue; physically 2–2.5×).
- **Padding:** padding can't be distinguished from real air; the GUI shows the padding value of the first slice only.
- **Supported data:** single-frame, monochrome, 8/16-bit CT with regular slice spacing. Irregular or multi-frame series are refused with a message.
- **Geometry checks:** done only at inspection; files changed on disk before **Load volume** are not detected (only a change of image size is).
- **Camera:** the volume disappears if the camera enters the box (back-face culling; audit finding 1.6, not fixed).
- **Practical:** loading blocks the UI; changing the data requires **Load volume** again. The step size is at least 0.2 mm (frame time not measured). Esc quits immediately. Tested on Windows / Visual Studio only (macOS expected to work, untested); the first configure takes 10–20 min (vcpkg builds the libraries).

## 6. Likely questions

- **Why is X-ray mode not emission-absorption?**
  X-ray mode models what a radiograph measures: X-rays are only *absorbed* on their way through the body (Beer-Lambert), and tissue does not emit light. Computed from a CT volume, such an image is called a **DRR (digitally reconstructed radiograph)**. It is the mode we agreed with our teacher; emission-absorption is an extra visualisation, not a physical model.
- **What is the difference between the two modes?**
  X-ray *adds up* σ × step along the whole ray, and the order doesn't matter, so front and back count equally: a front view is the **mirror image** of the back view (the same sums, with left and right swapped). Emission-absorption composites **front to back**: each sample is weighted by `(1 − A)`, the light still passing through what is in front, so near structures hide far ones and give a sense of depth.
- **Why does the step size not change the brightness?**
  Because we integrate in **millimetres**: each sample adds `σ × stepMm`. Halving the step doubles the number of samples but halves each contribution, so the sum (the integral of σ along the ray) stays the same; only sampling noise changes. Before we switched to mm (step 6), steps were in cube units and brightness depended on the view direction.
- **Why can't you isolate the liver?**
  The transfer function only sees the HU value. Liver, spleen, kidneys and muscle have similar HU (about 40–150), so they fall into the same class. Isolating one organ would need segmentation (spatial information), not a transfer function.
- **What is post-classification?**
  We interpolate the HU value first (trilinear 3D texture) and then classify it with the lookup table. Pre-classification would classify voxels first and interpolate σ, which blurs class boundaries differently and needs a new 3D texture for every transfer-function change.
- **Why the +0.5 in the texture coordinate?**
  Texel *i* covers `[i, i+1) / N` and its centre is at `(i + 0.5) / N`. The offset has two effects:
  - **Rounding instead of truncating:** without it, `GL_NEAREST` picks texel `floor(HU + 1024)`, so a fractional HU is always rounded *down* (e.g. −0.3 → −1). With it, the texel is `floor(HU + 1024 + 0.5)`, the HU rounded to the nearest integer (−0.3 → 0).
  - **No boundary ambiguity:** without it, every whole HU would sit exactly on the boundary between two texels, where tiny floating-point errors can select the neighbouring texel, and so possibly the neighbouring class. With it, whole HU values sit on texel centres.
- **Doesn't emission-absorption need light sources?**
  No. The "emission" is the colour the transfer function assigns to each tissue class, not light coming from a source. Neither mode has lights, shading or scattering: X-ray mode only absorbs, and emission-absorption absorbs and adds each class's colour.
- **How do you know the slice order?**
  From Image Position projected onto the slice normal (row × column direction), not from file names or Instance Numbers, which are not guaranteed to be spatial.
- **What is the padding and why air?**
  The pixels outside the scanner's circular field of view. They were never measured, so they must not absorb; air (−1000 HU, σ = 0) does exactly that.
- **Why a white background in X-ray mode?**
  Absorption can only *darken* the background, like an X-ray film: dense tissue dark, empty space white.

## 7. Build, run, history

- **Platforms:** Windows / Visual Studio 2022 is tested. macOS (Apple Silicon or Intel, OpenGL 4.1 core) is expected to work but untested; its build steps are in the README.
- **Build and run:** see [`README.md`](../README.md). In short (Windows): install Visual Studio 2022, CMake, Git and vcpkg; then
  `cmake -S . -B build -G "Visual Studio 17 2022" -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake` and `cmake --build build --config Debug`; run `build\Debug\ACG.exe` from the repository root.
- **Change history:** [`Agent_Timeline.md`](../Agent_Timeline.md), one entry per step with what changed, why, how to test and limitations.
- **Code review:** [`docs/Copilot_Code_Audit.md`](Copilot_Code_Audit.md), the audit of the initial DICOM code and the cleanup order that followed.
- **Rules for working on the code:** [`CLAUDE.md`](../CLAUDE.md).
