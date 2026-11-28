#pragma once

#include "framework/includes.h"
#include "framework/camera.h"
#include "framework/scenenode.h"
#include "framework/light.h"
#include "dicom/dicom_loader.h"

#include <array>
#include <glm/vec2.hpp>

class VolumeMaterial;

class Application
{
public:
	static Application* instance;
	
	static Camera* camera;
	std::vector<SceneNode*> node_list;
	SceneNode* volumeNode = nullptr;
	VolumeMaterial* volumeMaterial = nullptr;
	glm::vec4 ambient_light;
	glm::vec3 background_color;
	// Empty: the CT renderer uses no lights. Kept because the framework's
	// StandardMaterial reads it (and handles an empty list).
	std::vector<Light*> light_list;

	int window_width;
	int window_height;

	bool flag_grid;
	bool flag_wireframe;

	bool close = false;
	bool dragging;
	glm::vec2 mousePosition;
	glm::vec2 lastMousePosition;
	// --- DICOM workflow state ---
	// 1. Data: folder inspection and the loaded volume.
	std::array<char, 1024> dicomFolderPath{};
	DicomFolderInspection dicomFolderInspection;   // empty until Inspect succeeds
	int selectedDicomAcquisition = 0;
	std::string folderStatus;                      // Inspect error
	// Metadata of the loaded volume (size, spacing, HU range, padding). Its voxel
	// data (modalityValues) is freed after upload + histogram: changing the data
	// requires clicking Load volume again.
	DicomVolume dicomVolume;
	std::vector<size_t> huHistogram;               // kHistogramBins counts; empty = no volume
	bool histogramLogScale = true;                 // log10(1 + count) vs linear count
	GLuint ctVolumeTexture = 0;                    // 0 = no volume loaded
	std::string loadStatus;                        // Load volume error, names the failing stage
	// 2. Slice preview.
	DicomSlicePixels previewSlice;
	GLuint previewTexture = 0;
	int previewSliceIndex = 0;
	bool previewReady = false;
	std::string previewStatus;
	// Display window in HU, used ONLY by the 2D preview (the 3D view uses the
	// transfer function). Reset from the DICOM tags when a new acquisition is selected.
	float previewWindowCenter = 40.f;
	float previewWindowWidth = 350.f;
	// 3. Rendering: transfer function, absorption scale and step live in VolumeMaterial.

	void init(GLFWwindow* window);
	void update(float dt);
	void render();
	void renderGUI();
	~Application();

	void onKeyDown(int key, int scancode);
	void onKeyUp(int key, int scancode);
	void onRightMouseDown();
	void onRightMouseUp();
	void onLeftMouseDown();
	void onLeftMouseUp();
	void onMiddleMouseDown();
	void onMiddleMouseUp();
	void onMousePosition(double xpos, double ypos);
	void onScroll(double xOffset, double yOffset);
	void onWindowSize(int width, int height);

private:
	// Fixed side panels (pixels); the 3D view is rendered only between them.
	static constexpr float kLeftPanelWidth = 380.f;
	static constexpr float kRightPanelWidth = 420.f;

	void renderViewSection();
	void setCameraView(const glm::vec3& eye, const glm::vec3& up);
	void renderDataSection();
	void renderPreviewSection();
	void renderRenderingSection();
	void renderHuHistogram();

	void inspectFolder();
	void selectAcquisition(int index);
	void resetDicomVolume();
	void loadSelectedVolume();
	bool uploadDicomVolumeTexture(std::string& errorMessage);

	void loadPreviewSlice(int sliceIndex, bool resetWindowFromFile);
	void updatePreviewTexture();
};