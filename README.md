# Advanced Computer Graphics

Direct volume rendering of medical CT data (DICOM), built on the course lab framework.

## Build guide (Windows / Visual Studio)

The build is only tested on Windows with Visual Studio 2022. Mac and Linux are not supported by the team.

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

## Using the application

The application's **DICOM CT Folder Inspection** panel accepts a folder path, searches it recursively, groups CT instances by Series Instance UID, acquisition number and temporal position, orders slices by patient-space position, and shows each group's geometry. Select an acquisition and slice to preview its 2D image; window center and width can be adjusted. Click **Assemble CPU volume** to decode and stack every slice of a geometry-validated acquisition in patient-space order. Then click **Upload 3D texture to GPU** to allocate a full-resolution `R32F` texture of HU values with `GL_LINEAR` filtering. Pixel padding (the area outside the scanner's circular field of view) is stored as air (−1000 HU); after assembly the panel shows the file's Pixel Padding Value and how many voxels were replaced. The panel checks the GPU's maximum 3D texture dimension and reports upload errors. After upload, **Render CT volume** switches the scene's volume material to the CT ray marcher (nothing is drawn before a CT volume is uploaded). CT intensity is mapped to density using the current window center and width. For example, `res/DICOM/.../series-000003` reports two acquisition groups (217 and 284 slices).
