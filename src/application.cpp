#include "application.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>
#include <glm/geometric.hpp>
#include <cfloat>
#include <iterator>

Camera* Application::camera = nullptr;

namespace
{
    // Everything the renderer needs to place the volume and measure it in mm.
    struct VolumeGeometry
    {
        glm::mat4 model;          // proxy cube (-1..1) -> scene
        glm::vec3 halfAxisXMm;    // columns of L, the shader's local-to-mm matrix
        glm::vec3 halfAxisYMm;
        glm::vec3 halfAxisZMm;
        float defaultStepMm;      // half the smallest voxel spacing
    };

    // Pure function: the volume's DICOM geometry -> model matrix and L.
    VolumeGeometry buildVolumeModelMatrix(const DicomVolume& v)
    {
        // Full edge vectors of the volume box in patient space (mm):
        // x = along a row (across columns), y = down the columns (across rows),
        // z = across all slices.
        const glm::dvec3 rowDirection(v.orientation[0], v.orientation[1], v.orientation[2]);
        const glm::dvec3 columnDirection(v.orientation[3], v.orientation[4], v.orientation[5]);
        const glm::dvec3 sliceStep(v.sliceStepVectorMm[0], v.sliceStepVectorMm[1], v.sliceStepVectorMm[2]);
        const glm::dvec3 xAxisMm = rowDirection * (v.columnSpacingMm * v.width);
        const glm::dvec3 yAxisMm = columnDirection * (v.rowSpacingMm * v.height);
        const glm::dvec3 zAxisMm = sliceStep * static_cast<double>(v.depth);

        // The proxy cube spans -1..1 on each local axis, so one local unit is
        // HALF an edge. These half-axis vectors are the single source for both
        // the model matrix (below) and the shader's local-to-mm matrix L.
        // model = patientToWorld * scale(modelScale) * L, so L and the model
        // matrix can never disagree: they differ only by a rotation and a
        // uniform scale, which do not change ratios of lengths.
        VolumeGeometry geometry;
        geometry.halfAxisXMm = glm::vec3(xAxisMm * 0.5);
        geometry.halfAxisYMm = glm::vec3(yAxisMm * 0.5);
        geometry.halfAxisZMm = glm::vec3(zAxisMm * 0.5);

        // Fit the longest edge (2 x half axis) into 2 scene units.
        const float maximumHalfExtent = std::max({ glm::length(geometry.halfAxisXMm),
            glm::length(geometry.halfAxisYMm), glm::length(geometry.halfAxisZMm) });
        const float modelScale = 1.f / maximumHalfExtent;
        glm::mat4 model(1.f);
        model[0] = glm::vec4(geometry.halfAxisXMm * modelScale, 0.f);
        model[1] = glm::vec4(geometry.halfAxisYMm * modelScale, 0.f);
        model[2] = glm::vec4(geometry.halfAxisZMm * modelScale, 0.f);

        // DICOM geometry is in patient LPS space (+x left, +y posterior,
        // +z superior), but the scene is Y-up with the default camera on +Z.
        // Rotate patient space so superior -> +Y (upright torso),
        // anterior -> +Z (patient faces the default camera) and
        // left -> +X. This is a proper rotation (det = +1), so the
        // anatomy is not mirrored.
        const glm::mat4 patientToWorld(
            glm::vec4(1.f, 0.f, 0.f, 0.f),  // patient +x (left)      -> world +X
            glm::vec4(0.f, 0.f, -1.f, 0.f), // patient +y (posterior) -> world -Z
            glm::vec4(0.f, 1.f, 0.f, 0.f),  // patient +z (superior)  -> world +Y
            glm::vec4(0.f, 0.f, 0.f, 1.f));
        geometry.model = patientToWorld * model;

        // Default ray step: half the smallest voxel spacing, so no voxel is skipped.
        const double smallestSpacingMm = std::min({ v.columnSpacingMm,
            v.rowSpacingMm, glm::length(sliceStep) });
        geometry.defaultStepMm = static_cast<float>(0.5 * smallestSpacingMm);
        return geometry;
    }
}

void Application::init(GLFWwindow* window)
{
    this->instance = this;
    int windowWidth = 0;
    int windowHeight = 0;
    glfwGetFramebufferSize(window, &windowWidth, &windowHeight);

    // OpenGL flags
    glEnable(GL_CULL_FACE); // draw only front faces (back faces are skipped)
    glEnable(GL_DEPTH_TEST); // check the occlusions using the Z buffer

    // Create camera. The aspect ratio is corrected every frame in render() to
    // the 3D area between the GUI panels.
    this->camera = new Camera();
    this->camera->lookAt(glm::vec3(1.f, 1.5f, 4.f), glm::vec3(0.f, 0.0f, 0.f), glm::vec3(0.f, 1.f, 0.f));
    this->camera->setPerspective(60.f, windowWidth / (float)std::max(1, windowHeight), 0.1f, 500.f);

    this->flag_grid = true;
    this->flag_wireframe = false;

    this->ambient_light = glm::vec4(0.75f, 0.75f, 0.75f, 1.f);
    // White background: the absorption-only CT shader can only darken it,
    // which gives X-ray-like contrast (dense tissue dark, empty space white).
    this->background_color = glm::vec3(1.f, 1.f, 1.f);

    // Add the volume node
    SceneNode* volume = new SceneNode("Volume Node");
    volume->mesh = Mesh::Get("res/meshes/cube.obj");
    this->volumeMaterial = new VolumeMaterial();
    volume->material = this->volumeMaterial;
    this->volumeNode = volume;
    this->node_list.push_back(volume);
}


void Application::update(float dt)
{
    // Mouse update
    glm::vec2 delta = this->lastMousePosition - this->mousePosition;
    if (this->dragging) {
        this->camera->orbit(-delta.x * dt, delta.y * dt);
    }
    this->lastMousePosition = this->mousePosition;
}

void Application::render()
{
    // Set the clear color (the background color)
    glClearColor(background_color.x, background_color.y, background_color.z, 1.0f);

    // Clear the window and the depth buffer
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    // Render the 3D view only into the area between the two GUI panels, with the
    // camera's aspect ratio matching that area, so the volume is centred and not
    // stretched. Recomputed every frame, so window resizes are handled too.
    const ImGuiIO& io = ImGui::GetIO();
    const int framebufferWidth = static_cast<int>(io.DisplaySize.x * io.DisplayFramebufferScale.x);
    const int framebufferHeight = static_cast<int>(io.DisplaySize.y * io.DisplayFramebufferScale.y);
    const int viewX = static_cast<int>(kLeftPanelWidth * io.DisplayFramebufferScale.x);
    const int viewWidth = std::max(1, framebufferWidth - viewX -
        static_cast<int>(kRightPanelWidth * io.DisplayFramebufferScale.x));
    const int viewHeight = std::max(1, framebufferHeight);
    glViewport(viewX, 0, viewWidth, viewHeight);
    this->camera->setAspectRatio(viewWidth / static_cast<float>(viewHeight));
    this->camera->updateProjectionMatrix();

    // Set flags
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);

    for (unsigned int i = 0; i < this->node_list.size(); i++)
    {
        this->node_list[i]->render(this->camera);

        if (this->flag_wireframe) this->node_list[i]->renderWireframe(this->camera);
    }

    // Draw the floor grid
    if (this->flag_grid) drawGrid();
}

// ---------------------------------------------------------------------------
// GUI: two fixed side panels around the 3D view.
//   left:  title, frame rate, 1. Data, 2. Slice preview
//   right: 3. Rendering, View
// Processing lives in the helper functions further below.
// ---------------------------------------------------------------------------

namespace
{
    // Consistent message colours: errors red, warnings orange.
    void showError(const std::string& text)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.f, 0.35f, 0.35f, 1.f));
        ImGui::TextWrapped("%s", text.c_str());
        ImGui::PopStyleColor();
    }

    void showWarning(const std::string& text)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.f, 0.65f, 0.2f, 1.f));
        ImGui::TextWrapped("%s", text.c_str());
        ImGui::PopStyleColor();
    }

    // Short hover help for the previous widget.
    void tooltip(const char* text)
    {
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", text);
    }

    // Starts a fixed, full-height side panel.
    void beginSidePanel(const char* name, float x, float width)
    {
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos(ImVec2(x, 0.f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(width, display.y), ImGuiCond_Always);
        ImGui::Begin(name, nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar);
        // Widgets end 150 px before the right edge, so all labels form one column.
        ImGui::PushItemWidth(-150.f);
    }

    void endSidePanel()
    {
        ImGui::PopItemWidth();
        ImGui::End();
    }
}

void Application::renderGUI()
{
    const ImGuiIO& io = ImGui::GetIO();

    beginSidePanel("Data panel", 0.f, kLeftPanelWidth);
    ImGui::Text("CT Volume Renderer");
    ImGui::TextDisabled("Direct volume rendering of CT data");
    ImGui::TextDisabled("%.0f FPS (%.1f ms per frame)", io.Framerate, 1000.f / std::max(io.Framerate, 1.f));
    ImGui::Separator();
    if (ImGui::CollapsingHeader("1. Data", ImGuiTreeNodeFlags_DefaultOpen))
        this->renderDataSection();
    if (ImGui::CollapsingHeader("2. Slice preview", ImGuiTreeNodeFlags_DefaultOpen))
        this->renderPreviewSection();
    endSidePanel();

    beginSidePanel("Rendering panel", io.DisplaySize.x - kRightPanelWidth, kRightPanelWidth);
    if (ImGui::CollapsingHeader("3. Rendering", ImGuiTreeNodeFlags_DefaultOpen))
        this->renderRenderingSection();
    if (ImGui::CollapsingHeader("View"))   // collapsed by default
        this->renderViewSection();
    endSidePanel();
}

void Application::renderViewSection()
{
    ImGui::ColorEdit3("Background", &this->background_color.x);
    tooltip("The colour every ray ends on. X-ray mode can only darken it.");
    ImGui::Checkbox("Show grid", &this->flag_grid);
    ImGui::SameLine();
    ImGui::Checkbox("Show bounding box", &this->flag_wireframe);
    tooltip("Edges of the proxy cube that the rays are marched through.");
}

void Application::setCameraView(const glm::vec3& eye, const glm::vec3& up)
{
    // The volume is centred at the origin and fits in -1..1; at distance 4 with
    // a 60 degree field of view it fills the 3D area with some margin.
    this->camera->lookAt(eye, glm::vec3(0.f), up);
    this->camera->fov = 60.f;   // also undo scroll-wheel zoom
    this->camera->updateProjectionMatrix();
}

void Application::renderDataSection()
{
    ImGui::InputText("Folder path", this->dicomFolderPath.data(), this->dicomFolderPath.size());
    tooltip("Folder with the DICOM files of one study; searched recursively.");
    if (ImGui::Button("Inspect"))
        this->inspectFolder();
    if (!this->folderStatus.empty())
        showError(this->folderStatus);

    const std::vector<DicomAcquisitionSummary>& acquisitions = this->dicomFolderInspection.acquisitions;
    if (acquisitions.empty())
        return;

    ImGui::TextWrapped("%zu CT acquisition(s), %zu unreadable file(s), %zu non-CT file(s)",
        acquisitions.size(), this->dicomFolderInspection.unreadableFiles,
        this->dicomFolderInspection.nonCtFiles);

    std::vector<const char*> labels;
    for (const DicomAcquisitionSummary& acquisition : acquisitions)
        labels.push_back(acquisition.label.c_str());
    int selected = this->selectedDicomAcquisition;
    if (ImGui::Combo("Acquisition", &selected, labels.data(), static_cast<int>(labels.size())))
        this->selectAcquisition(selected);
    tooltip("Slices are grouped by series, acquisition number and time point.");

    const DicomAcquisitionSummary& acquisition = acquisitions[this->selectedDicomAcquisition];
    ImGui::TextWrapped("%u x %u x %zu slices, slice spacing %.2f mm, geometry ready: %s",
        acquisition.columns, acquisition.rows, acquisition.sliceCount,
        acquisition.meanSliceSpacingMm, acquisition.hasConsistentGeometry ? "yes" : "no");
    if (acquisition.duplicatePositionCount > 0)
        showWarning("Repeated slice positions: " + std::to_string(acquisition.duplicatePositionCount));
    if (acquisition.multiFrameInstanceCount > 0)
        showWarning("Multi-frame files (not supported): " + std::to_string(acquisition.multiFrameInstanceCount));

    ImGui::BeginDisabled(!acquisition.hasConsistentGeometry);
    if (ImGui::Button("Load volume"))
        this->loadSelectedVolume();
    ImGui::EndDisabled();
    tooltip("Decodes all slices to HU, uploads them to the GPU and shows the volume (takes a few seconds).");
    if (!acquisition.hasConsistentGeometry)
        showWarning("This acquisition cannot be loaded: its slices do not form a regular grid.");
    if (!this->loadStatus.empty())
        showError(this->loadStatus);

    if (this->ctVolumeTexture == 0)
        return;

    // Short summary of the loaded volume.
    const DicomVolume& v = this->dicomVolume;
    const double sliceSpacingMm = glm::length(glm::dvec3(
        v.sliceStepVectorMm[0], v.sliceStepVectorMm[1], v.sliceStepVectorMm[2]));
    // From the dimensions: the voxel data itself was freed after upload.
    const size_t voxelCount = static_cast<size_t>(v.width) * v.height * v.depth;
    const double paddingPercent = voxelCount > 0 ? 100.0 * v.paddingVoxelCount / voxelCount : 0.0;
    ImGui::SeparatorText("Loaded volume");
    ImGui::Text("%u x %u x %u voxels", v.width, v.height, v.depth);
    ImGui::Text("Spacing %.2f x %.2f x %.2f mm", v.columnSpacingMm, v.rowSpacingMm, sliceSpacingMm);
    if (v.hasNonPaddingVoxels)
        ImGui::Text("HU range %.0f to %.0f (excluding padding)", v.minimumValue, v.maximumValue);
    if (!v.padding.hasPaddingValue)
        ImGui::TextWrapped("Padding: no Pixel Padding Value in these files");
    else if (v.padding.hasPaddingRange)
        ImGui::TextWrapped("Padding %.0f to %.0f HU: %.1f %% of voxels replaced by air",
            std::min(v.padding.paddingValueHu, v.padding.paddingLimitHu),
            std::max(v.padding.paddingValueHu, v.padding.paddingLimitHu), paddingPercent);
    else
        ImGui::TextWrapped("Padding %.0f HU: %.1f %% of voxels replaced by air",
            v.padding.paddingValueHu, paddingPercent);
    tooltip("Pixels outside the scanner's circular field of view, stored as air (-1000 HU).");
    ImGui::Text("GPU memory %.1f MiB (R32F)", voxelCount * sizeof(float) / (1024.0 * 1024.0));
}

void Application::renderPreviewSection()
{
    const std::vector<DicomAcquisitionSummary>& acquisitions = this->dicomFolderInspection.acquisitions;
    if (acquisitions.empty())
    {
        ImGui::TextDisabled("Inspect a folder first.");
        return;
    }
    const DicomAcquisitionSummary& acquisition = acquisitions[this->selectedDicomAcquisition];

    int slice = this->previewSliceIndex + 1;
    if (ImGui::SliderInt("Slice", &slice, 1, static_cast<int>(acquisition.orderedFiles.size())))
        this->loadPreviewSlice(slice - 1, false);   // keep the user's window (audit 1.4)
    tooltip("Slices in spatial order (sorted along the slice normal).");

    // The window only affects this 2D preview; the 3D view uses the transfer function.
    bool windowChanged = false;
    windowChanged |= ImGui::DragFloat("Window center", &this->previewWindowCenter,
        1.f, -2000.f, 4000.f, "%.0f HU", ImGuiSliderFlags_AlwaysClamp);
    tooltip("2D preview only: the HU value shown as mid grey. The 3D view uses the transfer function.");
    windowChanged |= ImGui::DragFloat("Window width", &this->previewWindowWidth,
        1.f, 1.f, 8000.f, "%.0f HU", ImGuiSliderFlags_AlwaysClamp);
    tooltip("2D preview only: the HU range mapped from black to white.");
    if (windowChanged)
        this->updatePreviewTexture();

    if (!this->previewStatus.empty())
        showError(this->previewStatus);
    if (!this->previewReady)
        return;

    // At most the panel width (about 360 px), so the left panel fits without scrolling.
    const float imageWidth = std::max(1.f, std::min(ImGui::GetContentRegionAvail().x,
        static_cast<float>(this->previewSlice.columns)));
    const float imageHeight = imageWidth * this->previewSlice.rows / this->previewSlice.columns;
    ImGui::Image((ImTextureID)(intptr_t)this->previewTexture, ImVec2(imageWidth, imageHeight));
}

void Application::renderRenderingSection()
{
    VolumeMaterial& material = *this->volumeMaterial;

    // Render mode. Switching sets the recommended background once; it can still
    // be changed in the View section afterwards.
    const char* modeNames[] = { "X-ray (absorption only)", "Emission-absorption (color, extra)" };
    int mode = static_cast<int>(material.renderMode);
    if (ImGui::Combo("Render mode", &mode, modeNames, IM_ARRAYSIZE(modeNames)))
    {
        material.renderMode = static_cast<VolumeMaterial::RenderMode>(mode);
        this->background_color = material.renderMode == VolumeMaterial::RenderMode::XRay
            ? glm::vec3(1.f)      // X-ray: absorption can only darken a white "film"
            : glm::vec3(0.1f);    // emission-absorption: colours read best on dark grey
    }
    tooltip("X-ray: sum of absorption along each ray, like a radiograph.\n"
        "Emission-absorption: classes glow in their colour; nearer structures hide farther ones.");
    const bool colorMode = material.renderMode == VolumeMaterial::RenderMode::EmissionAbsorption;

    // Camera views: the patient faces +Z (front), their left side is +X, the head is +Y.
    if (ImGui::Button("Reset camera"))
        this->setCameraView(glm::vec3(1.f, 1.5f, 4.f), glm::vec3(0.f, 1.f, 0.f));
    tooltip("Start-up view (also undoes zoom).");
    ImGui::SameLine();
    if (ImGui::Button("Front"))
        this->setCameraView(glm::vec3(0.f, 0.f, 4.f), glm::vec3(0.f, 1.f, 0.f));
    tooltip("Look at the patient from the front.");
    ImGui::SameLine();
    if (ImGui::Button("Side"))
        this->setCameraView(glm::vec3(4.f, 0.f, 0.f), glm::vec3(0.f, 1.f, 0.f));
    tooltip("Look at the patient's left side.");
    ImGui::SameLine();
    if (ImGui::Button("Top"))
        this->setCameraView(glm::vec3(0.f, 4.f, 0.f), glm::vec3(0.f, 0.f, 1.f));
    tooltip("Look down from the head; the front of the patient is at the top of the screen.");

    ImGui::SeparatorText("Transfer function");
    this->renderHuHistogram();

    // Presets set visibility + sigma (never the ranges or colours, except Reset to
    // defaults) and reset the current mode's absorption scale to its default.
    struct PresetButton { const char* label; TransferFunctionPreset preset; const char* help; };
    const PresetButton presets[] = {
        { "All tissues", TransferFunctionPreset::AllTissues, "Every class visible with its default sigma." },
        { "Bone only", TransferFunctionPreset::BoneOnly, "Hide everything except bone." },
        { "Bone + vessels", TransferFunctionPreset::BoneAndVessels, "Skeleton and contrast-filled vessels only." },
        { "Lungs", TransferFunctionPreset::Lungs, "Lung tissue only; airways and vessels show as gaps." },
        { "Organs / soft tissue", TransferFunctionPreset::OrgansSoftTissue, "Soft tissue and enhanced organs/vessels only." },
        { "Reset to defaults", TransferFunctionPreset::ResetToDefaults, "Restore all classes (ranges, sigma, colours) and both absorption scales." },
    };
    ImGui::Text("Presets");
    for (size_t index = 0; index < std::size(presets); ++index)
    {
        if (index % 3 != 0)
            ImGui::SameLine();
        const bool clicked = ImGui::Button(presets[index].label);
        tooltip(presets[index].help);
        if (clicked)
        {
            applyPreset(presets[index].preset, material.tissueClasses);
            if (presets[index].preset == TransferFunctionPreset::ResetToDefaults)
            {
                material.absorptionScale[0] = VolumeMaterial::kDefaultAbsorptionScale[0];
                material.absorptionScale[1] = VolumeMaterial::kDefaultAbsorptionScale[1];
            }
            else
            {
                material.resetCurrentAbsorptionScale();
            }
            material.transferFunctionDirty = true;
        }
    }

    // Transfer function: each tissue class maps an HU range to sigma (per mm).
    // Any change marks the lookup texture dirty; it is rebuilt on the next draw.
    ImGui::Text("Classes: visible, %srange (HU), sigma (per mm)", colorMode ? "colour, " : "");
    tooltip("If ranges overlap, the class listed first wins.");
    for (size_t index = 0; index < material.tissueClasses.size(); ++index)
    {
        TissueClass& tissue = material.tissueClasses[index];
        ImGui::PushID(static_cast<int>(index));
        material.transferFunctionDirty |= ImGui::Checkbox("##visible", &tissue.visible);
        if (colorMode)
        {
            // Emitted colour; X-ray mode ignores it, so it is only shown here.
            ImGui::SameLine();
            material.transferFunctionDirty |= ImGui::ColorEdit3("##color", &tissue.color.r,
                ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel);
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.40f);
        material.transferFunctionDirty |= ImGui::DragIntRange2("##range", &tissue.minHu, &tissue.maxHu,
            1.f, kTransferFunctionMinHu, kTransferFunctionMaxHu, "%d", "%d HU", ImGuiSliderFlags_AlwaysClamp);
        tooltip("HU range of this class (drag either end). Use the histogram valleys as boundaries.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
        // AlwaysClamp: Ctrl+click typing cannot go outside the range (e.g. negative sigma).
        material.transferFunctionDirty |= ImGui::SliderFloat(tissue.name.c_str(), &tissue.sigmaPerMm,
            0.0001f, 0.05f, "%.4f", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        tooltip("sigma: absorption per mm of this tissue. Higher = darker in X-ray, more opaque in emission-absorption.");
        ImGui::PopID();
    }

    // Overlapping visible classes: the one listed first wins in the lookup table.
    const std::vector<TissueClass>& classes = material.tissueClasses;
    for (size_t first = 0; first < classes.size(); ++first)
    {
        for (size_t second = first + 1; second < classes.size(); ++second)
        {
            const TissueClass& a = classes[first];
            const TissueClass& b = classes[second];
            if (a.visible && b.visible && a.minHu <= b.maxHu && b.minHu <= a.maxHu)
                showWarning(a.name + " (" + std::to_string(a.minHu) + ".." + std::to_string(a.maxHu) + ") and " +
                    b.name + " (" + std::to_string(b.minHu) + ".." + std::to_string(b.maxHu) + ") overlap: " +
                    a.name + " wins (listed first)");
        }
    }
    if (!material.transferFunctionStatus.empty())
        showError(material.transferFunctionStatus);

    // The scale is a shader uniform, so it needs no table rebuild. Each render
    // mode keeps its own value (defaults: X-ray 1.0, emission-absorption 2.0).
    ImGui::SeparatorText("Ray marching");
    ImGui::SliderFloat("Absorption scale", &material.currentAbsorptionScale(), 0.1f, 10.f, "%.2f",
        ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    tooltip(colorMode
        ? "Multiplies every class's sigma in emission-absorption mode (default 2.0).\nEach render mode keeps its own value."
        : "Multiplies every class's sigma in X-ray mode (default 1.0).\nEach render mode keeps its own value.");
    // Minimum 0.2 mm: smaller steps can make one frame take seconds on a laptop
    // GPU, and Windows resets the GPU driver after 2 s (the app would crash).
    ImGui::SliderFloat("Step size", &material.stepMm, 0.2f, 5.f, "%.2f mm",
        ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    tooltip("Distance between samples along each ray, in mm. Smaller = more accurate but slower.\n"
        "Reset to half the smallest voxel spacing (at least 0.2 mm) on every Load volume.");
}

// HU histogram of the loaded volume, plotted over the volume's own HU range,
// with a log or linear count scale (log by default: on our data air outnumbers
// bone by about 10-15x) and the visible class ranges drawn as coloured bands on top.
void Application::renderHuHistogram()
{
    if (this->huHistogram.empty())
    {
        ImGui::TextDisabled("Load a volume to see its HU histogram.");
        return;
    }

    // Plot only the bins between the volume's own minimum and maximum HU
    // (non-padding), so the tissue peaks get more width than over -1024..3071.
    auto binOf = [](double hu) {
        return std::clamp(static_cast<int>(std::floor((hu - kTransferFunctionMinHu) / kHistogramBinHu)),
            0, kHistogramBins - 1);
    };
    const DicomVolume& v = this->dicomVolume;
    const int firstBin = v.hasNonPaddingVoxels ? binOf(v.minimumValue) : 0;
    const int lastBin = v.hasNonPaddingVoxels ? binOf(v.maximumValue) : kHistogramBins - 1;
    const int binCount = lastBin - firstBin + 1;
    const int rangeStartHu = kTransferFunctionMinHu + firstBin * kHistogramBinHu;        // inclusive
    const int rangeEndHu = kTransferFunctionMinHu + (lastBin + 1) * kHistogramBinHu;     // exclusive

    ImGui::Checkbox("Log scale", &this->histogramLogScale);
    tooltip("Log: small classes like bone stay visible next to the air peak.\n"
        "Linear: the true proportions.");
    std::vector<float> heights(binCount);
    for (int i = 0; i < binCount; ++i)
    {
        const double count = static_cast<double>(this->huHistogram[firstBin + i]);
        heights[i] = static_cast<float>(this->histogramLogScale ? std::log10(1.0 + count) : count);
    }
    ImGui::PlotHistogram("##huHistogram", heights.data(), binCount,
        0, nullptr, 0.f, FLT_MAX, ImVec2(ImGui::GetContentRegionAvail().x, 110.f));

    // The bars are drawn inside the frame minus its padding: map HU to x there,
    // with the same plotted range as the bars.
    const ImVec2 padding = ImGui::GetStyle().FramePadding;
    const ImVec2 plotMin(ImGui::GetItemRectMin().x + padding.x, ImGui::GetItemRectMin().y + padding.y);
    const ImVec2 plotMax(ImGui::GetItemRectMax().x - padding.x, ImGui::GetItemRectMax().y - padding.y);
    auto huToX = [&](float hu) {
        return plotMin.x + (hu - rangeStartHu) / static_cast<float>(rangeEndHu - rangeStartHu) * (plotMax.x - plotMin.x);
    };
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    for (const TissueClass& tissue : this->volumeMaterial->tissueClasses)
    {
        // Clip each band to the plotted range; skip classes entirely outside it.
        const int bandStart = std::max(tissue.minHu, rangeStartHu);
        const int bandEnd = std::min(tissue.maxHu + 1, rangeEndHu);
        if (!tissue.visible || bandStart >= bandEnd)
            continue;
        const ImU32 color = IM_COL32(static_cast<int>(tissue.color.r * 255), static_cast<int>(tissue.color.g * 255),
            static_cast<int>(tissue.color.b * 255), 70);
        drawList->AddRectFilled(ImVec2(huToX(static_cast<float>(bandStart)), plotMin.y),
            ImVec2(huToX(static_cast<float>(bandEnd)), plotMax.y), color);
    }

    if (ImGui::IsItemHovered())
    {
        const float t = (ImGui::GetIO().MousePos.x - plotMin.x) / (plotMax.x - plotMin.x);
        const int bin = firstBin + std::clamp(static_cast<int>(t * binCount), 0, binCount - 1);
        const int binMinHu = kTransferFunctionMinHu + bin * kHistogramBinHu;
        ImGui::SetTooltip("HU %d..%d: %zu voxels", binMinHu, binMinHu + kHistogramBinHu - 1, this->huHistogram[bin]);
    }

    ImGui::Text("%d HU", rangeStartHu);
    ImGui::SameLine();
    const char* middle = this->histogramLogScale ? "log count; bands = visible classes"
                                                 : "linear count; bands = visible classes";
    ImGui::SetCursorPosX((ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(middle).x) * 0.5f);
    ImGui::TextDisabled("%s", middle);
    ImGui::SameLine();
    const std::string right = std::to_string(rangeEndHu - 1) + " HU";
    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(right.c_str()).x);
    ImGui::Text("%s", right.c_str());
}

// ---------------------------------------------------------------------------
// DICOM workflow helpers
// ---------------------------------------------------------------------------

// Inspect button: scans the typed folder, lists its CT acquisitions and shows
// slice 1 of the first one. Clears any loaded volume.
void Application::inspectFolder()
{
    // Tidy the pasted text: Explorer's "Copy as path" adds quotes, and copied
    // text often has spaces or a newline at the ends.
    std::string text = this->dicomFolderPath.data();
    const size_t first = text.find_first_not_of(" \t\r\n\"");
    const size_t last = text.find_last_not_of(" \t\r\n\"");
    text = first == std::string::npos ? std::string() : text.substr(first, last - first + 1);
    // ImGui gives UTF-8 text; build the path from UTF-8 so folders with accents
    // (e.g. "Médica") work on Windows, where a plain char* path uses the ANSI code page.
    const std::filesystem::path folder(std::u8string(text.begin(), text.end()));

    DicomFolderInspection inspection;
    std::string errorMessage;
    const bool ok = DicomLoader::inspectFolder(folder, inspection, errorMessage);
    this->dicomFolderInspection = ok ? std::move(inspection) : DicomFolderInspection{};
    this->folderStatus = ok ? std::string() : std::move(errorMessage);
    this->previewReady = false;
    this->previewStatus.clear();
    this->resetDicomVolume();
    if (ok)
        this->selectAcquisition(0);
}

void Application::selectAcquisition(int index)
{
    this->selectedDicomAcquisition = index;
    this->resetDicomVolume();
    // A new acquisition starts at slice 1 with the window from its DICOM tags.
    this->loadPreviewSlice(0, true);
}

void Application::resetDicomVolume()
{
    // Stop the material from using the texture before deleting it.
    if (this->volumeMaterial)
        this->volumeMaterial->clearDicomVolume();
    if (this->ctVolumeTexture != 0)
        glDeleteTextures(1, &this->ctVolumeTexture);
    this->ctVolumeTexture = 0;
    this->dicomVolume = {};
    this->huHistogram.clear();
    this->loadStatus.clear();
}

// Assemble -> upload -> display the selected acquisition. Stops at the first
// failing stage and reports it. Blocks the UI while the slices are decoded.
void Application::loadSelectedVolume()
{
    this->resetDicomVolume();
    const DicomAcquisitionSummary& acquisition =
        this->dicomFolderInspection.acquisitions[this->selectedDicomAcquisition];

    std::string errorMessage;
    DicomVolume assembled;
    if (!DicomLoader::assembleVolume(acquisition, assembled, errorMessage))
    {
        this->loadStatus = "Assembly failed: " + errorMessage;
        return;
    }
    this->dicomVolume = std::move(assembled);

    if (!this->uploadDicomVolumeTexture(errorMessage))
    {
        this->loadStatus = "GPU upload failed: " + errorMessage;
        return;
    }

    const VolumeGeometry geometry = buildVolumeModelMatrix(this->dicomVolume);
    // Same 0.2 mm lower limit as the Step size slider (only matters for very fine scans).
    this->volumeMaterial->useDicomVolume(this->ctVolumeTexture, std::max(0.2f, geometry.defaultStepMm),
        geometry.halfAxisXMm, geometry.halfAxisYMm, geometry.halfAxisZMm);
    this->volumeNode->model = geometry.model;

    // The histogram is the last user of the voxel data on the CPU (the GPU has
    // its own copy, the 2D preview decodes its own slices), so free it afterwards.
    this->huHistogram = computeHuHistogram(this->dicomVolume.modalityValues,
        this->dicomVolume.paddingVoxelCount);
    std::vector<float>().swap(this->dicomVolume.modalityValues);
}

bool Application::uploadDicomVolumeTexture(std::string& errorMessage)
{
    const DicomVolume& v = this->dicomVolume;
    GLint maximumTextureSize = 0;
    glGetIntegerv(GL_MAX_3D_TEXTURE_SIZE, &maximumTextureSize);
    if (maximumTextureSize <= 0 ||
        v.width > static_cast<unsigned int>(maximumTextureSize) ||
        v.height > static_cast<unsigned int>(maximumTextureSize) ||
        v.depth > static_cast<unsigned int>(maximumTextureSize))
    {
        errorMessage = "the volume (" + std::to_string(v.width) + " x " + std::to_string(v.height) +
            " x " + std::to_string(v.depth) + ") exceeds the GPU's maximum 3D texture size (" +
            std::to_string(maximumTextureSize) + ").";
        return false;
    }

    // Clear errors left by earlier OpenGL calls, so the check below only
    // reports errors from this upload (audit 1.5).
    while (glGetError() != GL_NO_ERROR) {}

    GLuint texture = 0;
    glGenTextures(1, &texture);
    if (texture == 0)
    {
        errorMessage = "OpenGL could not allocate a texture object.";
        return false;
    }
    glBindTexture(GL_TEXTURE_3D, texture);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_R32F,
        static_cast<GLsizei>(v.width), static_cast<GLsizei>(v.height), static_cast<GLsizei>(v.depth),
        0, GL_RED, GL_FLOAT, v.modalityValues.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glBindTexture(GL_TEXTURE_3D, 0);

    const GLenum uploadError = glGetError();
    if (uploadError != GL_NO_ERROR)
    {
        glDeleteTextures(1, &texture);
        errorMessage = uploadError == GL_OUT_OF_MEMORY
            ? "the GPU ran out of memory for the full-resolution CT texture."
            : "OpenGL reported an error while uploading the CT 3D texture.";
        return false;
    }
    this->ctVolumeTexture = texture;
    return true;
}

// Decodes one slice of the selected acquisition (to HU) for the 2D preview.
// resetWindowFromFile: take the display window from the file's DICOM tags
// (only for a newly selected acquisition, so moving the slider keeps the user's window).
void Application::loadPreviewSlice(int sliceIndex, bool resetWindowFromFile)
{
    this->previewReady = false;
    this->previewSliceIndex = sliceIndex;
    const DicomAcquisitionSummary& acquisition =
        this->dicomFolderInspection.acquisitions[this->selectedDicomAcquisition];
    if (sliceIndex < 0 || static_cast<size_t>(sliceIndex) >= acquisition.orderedFiles.size())
    {
        this->previewStatus = "The selected slice index is outside this acquisition.";
        return;
    }

    DicomSlicePixels decoded;
    std::string errorMessage;
    if (!DicomLoader::decodeMonochromeSlice(acquisition.orderedFiles[sliceIndex], decoded, errorMessage))
    {
        this->previewStatus = std::move(errorMessage);
        return;
    }
    this->previewSlice = std::move(decoded);
    if (resetWindowFromFile)
    {
        // Window Center/Width (0028,1050/1051) of the file, or its value range.
        this->previewWindowCenter = static_cast<float>(this->previewSlice.windowCenter);
        this->previewWindowWidth = std::max(1.f, static_cast<float>(this->previewSlice.windowWidth));
    }
    this->previewStatus.clear();
    this->previewReady = true;
    this->updatePreviewTexture();
}

void Application::updatePreviewTexture()
{
    if (!this->previewReady || this->previewSlice.columns == 0 || this->previewSlice.rows == 0)
        return;

    // DICOM linear window: values below the window are black, above are white.
    const std::vector<float>& values = this->previewSlice.modalityValues;
    std::vector<unsigned char> rgba(values.size() * 4);
    const double center = this->previewWindowCenter;
    const double width = std::max(1.0, static_cast<double>(this->previewWindowWidth));
    const double lower = center - 0.5 - (width - 1.0) * 0.5;
    const double upper = center - 0.5 + (width - 1.0) * 0.5;
    for (size_t index = 0; index < values.size(); ++index)
    {
        double normalized = width <= 1.0
            ? (values[index] <= center - 0.5 ? 0.0 : 1.0)
            : (values[index] <= lower ? 0.0
                : values[index] > upper ? 1.0
                : ((values[index] - (center - 0.5)) / (width - 1.0) + 0.5));
        if (this->previewSlice.monochrome1)
            normalized = 1.0 - normalized;

        const unsigned char gray = static_cast<unsigned char>(
            std::clamp(std::lround(normalized * 255.0), 0L, 255L));
        rgba[index * 4] = gray;
        rgba[index * 4 + 1] = gray;
        rgba[index * 4 + 2] = gray;
        rgba[index * 4 + 3] = 255;
    }

    if (this->previewTexture == 0)
        glGenTextures(1, &this->previewTexture);
    if (this->previewTexture == 0)
    {
        this->previewStatus = "OpenGL could not allocate a texture for the DICOM preview.";
        this->previewReady = false;
        return;
    }
    glBindTexture(GL_TEXTURE_2D, this->previewTexture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8,
        static_cast<GLsizei>(this->previewSlice.columns),
        static_cast<GLsizei>(this->previewSlice.rows),
        0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glBindTexture(GL_TEXTURE_2D, 0);
}

Application::~Application()
{
    if (this->previewTexture != 0)
        glDeleteTextures(1, &this->previewTexture);
    this->resetDicomVolume();
    // Delete the volume material while the GL context still exists, so it can
    // release its transfer function texture.
    if (this->volumeNode)
        this->volumeNode->material = nullptr;
    delete this->volumeMaterial;
    this->volumeMaterial = nullptr;
}

// keycodes: https://www.glfw.org/docs/3.3/group__keys.html
void Application::onKeyDown(int key, int scancode)
{
    switch (key) {
    case GLFW_KEY_ESCAPE: // quit
        close = true;
        break;
    case GLFW_KEY_R:
        Shader::ReloadAll();
        break;
    }
}

void Application::onKeyUp(int key, int scancode) { }

void Application::onRightMouseDown()
{
    this->dragging = true;
    this->lastMousePosition = this->mousePosition;
}

void Application::onRightMouseUp()
{
    this->dragging = false;
    this->lastMousePosition = this->mousePosition;
}

void Application::onLeftMouseDown()
{
    this->dragging = true;
    this->lastMousePosition = this->mousePosition;
}

void Application::onLeftMouseUp()
{
    this->dragging = false;
    this->lastMousePosition = this->mousePosition;
}

void Application::onMiddleMouseDown() { }

void Application::onMiddleMouseUp() { }

void Application::onMousePosition(double xpos, double ypos) { }

void Application::onScroll(double xOffset, double yOffset)
{
    int min = (int)this->camera->min_fov;
    int max = (int)this->camera->max_fov;

    if (yOffset < 0) {
        this->camera->fov += 4.f;
        if (this->camera->fov > max) {
            this->camera->fov = (float)max;
        }
    }
    else {
        this->camera->fov -= 4.f;
        if (this->camera->fov < min) {
            this->camera->fov = (float)min;
        }
    }
    this->camera->updateProjectionMatrix();
}

void Application::onWindowSize(int width, int height)
{
    // Nothing to do: render() sets the 3D viewport (between the two panels) and
    // the camera's aspect ratio from the current size every frame.
}