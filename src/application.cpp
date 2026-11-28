#include "application.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>
#include <glm/geometric.hpp>
#include <cfloat>
#include <iterator>

bool render_wireframe = false;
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
    glfwGetFramebufferSize(window, &this->window_width, &this->window_height);

    // OpenGL flags
    glEnable(GL_CULL_FACE); // render both sides of every triangle
    glEnable(GL_DEPTH_TEST); // check the occlusions using the Z buffer

    // Create camera
    this->camera = new Camera();
    this->camera->lookAt(glm::vec3(1.f, 1.5f, 4.f), glm::vec3(0.f, 0.0f, 0.f), glm::vec3(0.f, 1.f, 0.f));
    this->camera->setPerspective(60.f, this->window_width / (float)this->window_height, 0.1f, 500.f); // set the projection to perspective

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
// DICOM GUI: three sections. Processing lives in the helper functions below.
// ---------------------------------------------------------------------------

void Application::renderGUI()
{
    if (ImGui::CollapsingHeader("1. Data", ImGuiTreeNodeFlags_DefaultOpen))
        this->renderDataSection();
    if (ImGui::CollapsingHeader("2. Slice preview", ImGuiTreeNodeFlags_DefaultOpen))
        this->renderPreviewSection();
    if (ImGui::CollapsingHeader("3. Rendering", ImGuiTreeNodeFlags_DefaultOpen))
        this->renderRenderingSection();

    if (ImGui::TreeNodeEx("Scene", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::ColorEdit3("Ambient light", (float*)&this->ambient_light);
        ImGui::ColorEdit3("Background color", (float*)&this->background_color);

        if (ImGui::TreeNode("Camera")) {
            this->camera->renderInMenu();
            ImGui::TreePop();
        }

        for (auto& node : this->node_list) {
            if (ImGui::TreeNode(node->name.c_str())) {
                node->renderInMenu();
                ImGui::TreePop();
            }
        }
        ImGui::TreePop();
    }
}

void Application::renderDataSection()
{
    const ImVec4 errorColor(1.f, 0.35f, 0.35f, 1.f);
    const ImVec4 warningColor(1.f, 0.65f, 0.2f, 1.f);

    ImGui::InputText("Folder path", this->dicomFolderPath.data(), this->dicomFolderPath.size());
    ImGui::SameLine();
    if (ImGui::Button("Inspect"))
        this->inspectFolder();
    if (!this->folderStatus.empty())
        ImGui::TextColored(errorColor, "%s", this->folderStatus.c_str());

    const std::vector<DicomAcquisitionSummary>& acquisitions = this->dicomFolderInspection.acquisitions;
    if (acquisitions.empty())
        return;

    ImGui::Text("CT acquisition groups: %zu | unreadable files: %zu | non-CT files: %zu",
        acquisitions.size(), this->dicomFolderInspection.unreadableFiles,
        this->dicomFolderInspection.nonCtFiles);

    std::vector<const char*> labels;
    for (const DicomAcquisitionSummary& acquisition : acquisitions)
        labels.push_back(acquisition.label.c_str());
    int selected = this->selectedDicomAcquisition;
    if (ImGui::Combo("Acquisition", &selected, labels.data(), static_cast<int>(labels.size())))
        this->selectAcquisition(selected);

    const DicomAcquisitionSummary& acquisition = acquisitions[this->selectedDicomAcquisition];
    ImGui::Text("%u x %u x %zu slices, slice spacing %.2f mm, geometry ready: %s",
        acquisition.columns, acquisition.rows, acquisition.sliceCount,
        acquisition.meanSliceSpacingMm, acquisition.hasConsistentGeometry ? "yes" : "no");
    if (acquisition.duplicatePositionCount > 0)
        ImGui::TextColored(warningColor, "Repeated slice positions: %zu", acquisition.duplicatePositionCount);
    if (acquisition.multiFrameInstanceCount > 0)
        ImGui::TextColored(warningColor, "Multi-frame files (not supported): %zu", acquisition.multiFrameInstanceCount);

    ImGui::BeginDisabled(!acquisition.hasConsistentGeometry);
    if (ImGui::Button("Load volume"))
        this->loadSelectedVolume();
    ImGui::EndDisabled();
    if (!acquisition.hasConsistentGeometry)
        ImGui::TextWrapped("This acquisition cannot be loaded: its slices do not form a regular grid.");
    if (!this->loadStatus.empty())
        ImGui::TextColored(errorColor, "%s", this->loadStatus.c_str());

    if (this->ctVolumeTexture == 0)
        return;

    // Short summary of the loaded volume.
    const DicomVolume& v = this->dicomVolume;
    const double sliceSpacingMm = glm::length(glm::dvec3(
        v.sliceStepVectorMm[0], v.sliceStepVectorMm[1], v.sliceStepVectorMm[2]));
    ImGui::Text("Loaded: %u x %u x %u voxels, spacing %.2f x %.2f x %.2f mm",
        v.width, v.height, v.depth, v.columnSpacingMm, v.rowSpacingMm, sliceSpacingMm);
    if (v.hasNonPaddingVoxels)
        ImGui::Text("HU range (excluding padding): %.0f to %.0f", v.minimumValue, v.maximumValue);
    // From the dimensions: the voxel data itself was freed after upload.
    const size_t voxelCount = static_cast<size_t>(v.width) * v.height * v.depth;
    const double paddingPercent = voxelCount > 0 ? 100.0 * v.paddingVoxelCount / voxelCount : 0.0;
    if (!v.padding.hasPaddingValue)
        ImGui::Text("Padding: no Pixel Padding Value in these files");
    else if (v.padding.hasPaddingRange)
        ImGui::Text("Padding: %.0f to %.0f HU (first slice), %zu voxels (%.1f %%) replaced by air",
            std::min(v.padding.paddingValueHu, v.padding.paddingLimitHu),
            std::max(v.padding.paddingValueHu, v.padding.paddingLimitHu),
            v.paddingVoxelCount, paddingPercent);
    else
        ImGui::Text("Padding: %.0f HU (first slice), %zu voxels (%.1f %%) replaced by air",
            v.padding.paddingValueHu, v.paddingVoxelCount, paddingPercent);
    ImGui::Text("GPU memory: %.1f MiB (R32F)", voxelCount * sizeof(float) / (1024.0 * 1024.0));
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

    // The window only affects this 2D preview; the 3D view uses the transfer function.
    bool windowChanged = false;
    windowChanged |= ImGui::DragFloat("Window center (HU, 2D only)", &this->previewWindowCenter,
        1.f, -2000.f, 4000.f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
    windowChanged |= ImGui::DragFloat("Window width (HU, 2D only)", &this->previewWindowWidth,
        1.f, 1.f, 8000.f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
    if (windowChanged)
        this->updatePreviewTexture();

    if (!this->previewStatus.empty())
        ImGui::TextColored(ImVec4(1.f, 0.35f, 0.35f, 1.f), "%s", this->previewStatus.c_str());
    if (!this->previewReady)
        return;

    const float imageWidth = std::max(1.f, std::min(ImGui::GetContentRegionAvail().x,
        static_cast<float>(this->previewSlice.columns)));
    const float imageHeight = imageWidth * this->previewSlice.rows / this->previewSlice.columns;
    ImGui::Image((ImTextureID)(intptr_t)this->previewTexture, ImVec2(imageWidth, imageHeight));
}

void Application::renderRenderingSection()
{
    VolumeMaterial& material = *this->volumeMaterial;

    // Render mode. Switching sets the recommended background once; it can still
    // be changed in the Scene panel afterwards.
    const char* modeNames[] = { "X-ray (absorption only)", "Emission-absorption (color, extra)" };
    int mode = static_cast<int>(material.renderMode);
    if (ImGui::Combo("Render mode", &mode, modeNames, IM_ARRAYSIZE(modeNames)))
    {
        material.renderMode = static_cast<VolumeMaterial::RenderMode>(mode);
        this->background_color = material.renderMode == VolumeMaterial::RenderMode::XRay
            ? glm::vec3(1.f)      // X-ray: absorption can only darken a white "film"
            : glm::vec3(0.1f);    // emission-absorption: colours read best on dark grey
    }
    const bool colorMode = material.renderMode == VolumeMaterial::RenderMode::EmissionAbsorption;

    this->renderHuHistogram();

    // Presets set visibility + sigma (never the ranges or colours, except Reset to
    // defaults) and reset the current mode's absorption scale to its default.
    struct PresetButton { const char* label; TransferFunctionPreset preset; };
    const PresetButton presets[] = {
        { "All tissues", TransferFunctionPreset::AllTissues },
        { "Bone only", TransferFunctionPreset::BoneOnly },
        { "Bone + vessels", TransferFunctionPreset::BoneAndVessels },
        { "Lungs", TransferFunctionPreset::Lungs },
        { "Organs / soft tissue", TransferFunctionPreset::OrgansSoftTissue },
        { "Reset to defaults", TransferFunctionPreset::ResetToDefaults },
    };
    ImGui::Text("Presets:");
    for (size_t index = 0; index < std::size(presets); ++index)
    {
        if (index % 3 != 0)
            ImGui::SameLine();
        if (ImGui::Button(presets[index].label))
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
    ImGui::Text("Transfer function (sigma per mm; first matching class wins)");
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
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
        material.transferFunctionDirty |= ImGui::SliderFloat(tissue.name.c_str(), &tissue.sigmaPerMm,
            0.0001f, 0.05f, "%.4f", ImGuiSliderFlags_Logarithmic);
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
                ImGui::TextColored(ImVec4(1.f, 0.65f, 0.2f, 1.f),
                    "%s (%d..%d) and %s (%d..%d) overlap: %s wins (listed first)",
                    a.name.c_str(), a.minHu, a.maxHu, b.name.c_str(), b.minHu, b.maxHu, a.name.c_str());
        }
    }
    if (!material.transferFunctionStatus.empty())
        ImGui::TextColored(ImVec4(1.f, 0.35f, 0.35f, 1.f), "%s", material.transferFunctionStatus.c_str());

    // The scale is a shader uniform, so it needs no table rebuild. Each render
    // mode keeps its own value (defaults: X-ray 1.0, emission-absorption 2.0).
    ImGui::SliderFloat(colorMode ? "Absorption scale (emission-absorption)" : "Absorption scale (X-ray)",
        &material.currentAbsorptionScale(), 0.1f, 10.f, "%.2f", ImGuiSliderFlags_Logarithmic);
    ImGui::SliderFloat("Step size (mm)", &material.stepMm, 0.05f, 5.f, "%.2f",
        ImGuiSliderFlags_Logarithmic);
}

// HU histogram of the loaded volume, log count scale (air outnumbers bone by
// ~100x), with the visible class ranges drawn as coloured bands on top.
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

void Application::inspectFolder()
{
    DicomFolderInspection inspection;
    std::string errorMessage;
    const bool ok = DicomLoader::inspectFolder(this->dicomFolderPath.data(), inspection, errorMessage);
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
    this->volumeMaterial->useDicomVolume(this->ctVolumeTexture, geometry.defaultStepMm,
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
    glViewport(0, 0, width, height);
    this->camera->setAspectRatio(width / (float)height);
    this->camera->updateProjectionMatrix();
}