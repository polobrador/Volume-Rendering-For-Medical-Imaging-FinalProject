# Advanced Computer Graphics

Direct volume rendering of medical CT data (DICOM), built on the course lab framework.

## Build guide (Windows / Visual Studio)

The build is tested on Windows with Visual Studio 2022. macOS is expected to work but is untested (see [macOS (Apple Silicon or Intel), untested](#macos-apple-silicon-or-intel-untested)). Linux is not tested.

All libraries (GLFW, GLEW, GLM, Dear ImGui, ImGuizmo and GDCM) are installed automatically by **vcpkg** from `vcpkg.json` in the repository root, at the versions pinned there. Nothing has to be installed by hand except the tools below.

### One-time setup

1. Install **Visual Studio 2022 Community** from [here](https://visualstudio.microsoft.com/free-developer-offers/) with the workload **"Desktop development with C++"**.
2. Install **CMake** (Windows x64 installer) from [here](https://cmake.org/download/) and choose **"Add CMake to PATH"**.
3. Install **Git** from [here](https://git-scm.com/downloads/win).
4. Install **vcpkg** once, in a short path without spaces (for example `C:\dev\vcpkg`):
   ```console
   git clone https://github.com/microsoft/vcpkg.git C:\dev\vcpkg
   C:\dev\vcpkg\bootstrap-vcpkg.bat
   ```
   You don't need to run `vcpkg install`; CMake does that from `vcpkg.json`.

### Clone and build

```console
git clone https://github.com/polobrador/Volume-Rendering-For-Medical-Imaging-FinalProject.git
cd Volume-Rendering-For-Medical-Imaging-FinalProject
cmake -S . -B build -G "Visual Studio 17 2022" -DCMAKE_TOOLCHAIN_FILE=<your-vcpkg-root>/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Debug
```

Replace `<your-vcpkg-root>` with your vcpkg folder, e.g. `C:/dev/vcpkg`.

> [!Important]
> **The first configure takes about 10–20 minutes**, because vcpkg downloads and compiles all dependencies (GDCM takes the longest). It may look stuck; let it finish. Later configures reuse vcpkg's binary cache and take seconds.

You can also open `build/ACG.sln` in Visual Studio and build/debug from there; `ACG` is the startup project.

### Run

Run `ACG` with the **repository root as the working directory**, because it loads `res/...` with relative paths. Visual Studio is already configured for this. From a terminal:

```console
build\Debug\ACG.exe
```

CT test data goes in `res/DICOM/` (ignored by git, never commit it: DICOM files can contain patient information).

### Troubleshooting

- **"CMake: The C Compiler is not able to compile a simple test program"**: the project path is probably too long. Clone it into a shorter folder (for example `C:\dev\`) and try again.
- **"Could not find a package configuration file provided by ..."**: the `-DCMAKE_TOOLCHAIN_FILE=...` argument is missing or points to the wrong folder. Delete the `build` folder and configure again with the correct vcpkg path.

## macOS (Apple Silicon or Intel), untested

Nobody in the team has built this on a Mac yet. The code requests an OpenGL core profile, which is what macOS needs, so it is expected to work. **If you test it, please report the result to the group (works / build error / render problem, with your Mac model and macOS version), so we can update this section.**

Requirements: macOS 12+, Xcode Command Line Tools (`xcode-select --install`), Homebrew, and a local vcpkg clone.

```bash
brew install cmake ninja pkg-config
git clone https://github.com/microsoft/vcpkg ~/vcpkg && ~/vcpkg/bootstrap-vcpkg.sh

# Apple Silicon: arm64 / arm64-osx    Intel: x86_64 / x64-osx
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_TOOLCHAIN_FILE=$HOME/vcpkg/scripts/buildsystems/vcpkg.cmake \
  -DVCPKG_TARGET_TRIPLET=arm64-osx -DCMAKE_OSX_ARCHITECTURES=arm64
cmake --build build

./build/ACG        # run from the repository root (relative res/ paths)
```

Notes:

- macOS has OpenGL 4.1 core only, which is enough for this project.
- The first configure builds all dependencies (10–20 min).
- Do not run the terminal under Rosetta on Apple Silicon (vcpkg would pick the Intel triplet).
- On Retina displays the GUI font looks slightly soft (known, cosmetic).
- If the volume looks blocky (no smooth interpolation between voxels), the GPU may not filter 32-bit float textures; please report it.

## Using the application

The window (1600 × 900) has two fixed panels with the 3D view between them: the **left panel** holds the title, the frame rate, **1. Data** and **2. Slice preview**; the **right panel** holds **3. Rendering** and a collapsed **View** section. Hover over a control for a short explanation. Errors are shown in red and warnings in orange, next to the control they concern.

1. **Data**: enter a folder path and click **Inspect**. The folder is searched recursively; CT slices are grouped by Series Instance UID, acquisition number and temporal position, and sorted by patient-space position. Choose an acquisition and click **Load volume**. This decodes every slice to HU, uploads a full-resolution `R32F` 3D texture and displays the volume (the window freezes for a few seconds while it loads). Pixel padding (the area outside the scanner's circular field of view) is stored as air (−1000 HU). After loading, a short summary shows dimensions, voxel spacing, HU range, the padding value and how many voxels became air, and the GPU memory used. If a stage fails, the error says which one (assembly or GPU upload). For example, `res/DICOM/.../series-000003` has two acquisitions (217 and 284 slices).
2. **Slice preview**: a slider to browse the 2D slices of the selected acquisition, and **Window center/width** (HU) for this 2D image only.
3. **Rendering**: the **transfer function**, which maps each CT value (HU) to an absorption coefficient sigma (per mm) through five tissue classes: Lung (−900..−500 HU), Fat (−150..−50), Soft tissue (−49..149), Contrast vessels (150..299) and Bone (300..3071). Air and other values get sigma 0.
   - The **HU histogram** of the loaded volume (16-HU bins, plotted from the volume's lowest to highest HU; **Log scale** checkbox to switch between log and linear counts) shows which HU values occur; the visible classes are drawn as coloured bands on it, and hovering shows the voxel count per bin. Air (≈ −1000), fat (≈ −100) and soft tissue (≈ +40) form the main peaks.
   - **Presets**: All tissues, Bone only, Bone + vessels, Lungs, Organs / soft tissue, and Reset to defaults. Presets set visibility and sigma (and reset the current mode's absorption scale); only Reset also restores the HU ranges and colours.
   - Per class: tick it to make it visible (untick → transparent), drag its **HU range**, and set its **sigma** (per mm). If two visible ranges overlap, a warning appears and the class listed first wins.
   - **Absorption scale** (one per render mode) makes the whole image lighter or darker; **Step size (mm)** sets the ray-marching step.
   - **Render mode** (top of the section): **X-ray (absorption only)**, the main mode: `pixel = background × exp(−Σ sigma × step)`, on a white background. **Emission-absorption (color, extra)**: every class emits its colour (a colour swatch appears next to each class) and absorbs with the same sigma; samples are composited front to back, so nearer structures hide those behind them, on a dark grey background. Switching modes sets the background; you can still change it in the Scene panel.

After loading, the voxel data is kept only on the GPU (the CPU copy is freed after the histogram is computed), so to change the data, click **Load volume** again.

Drag with the mouse to orbit the camera; scroll to zoom. In **3. Rendering**, **Reset camera** restores the start-up view (and zoom), and **Front**, **Side** and **Top** look at the patient from the front, from their left side, and from above the head (front of the patient at the top of the screen). **View** has the background colour, the floor grid and **Show bounding box** (the edges of the box the rays are marched through).
