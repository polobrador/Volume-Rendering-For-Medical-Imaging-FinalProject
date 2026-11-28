#pragma once

#include <filesystem>
#include <array>
#include <cstddef>
#include <string>
#include <vector>

// One CT acquisition found in a folder: the slices that belong together
// (same Series Instance UID + Acquisition Number + Temporal Position),
// already sorted along the slice normal.
struct DicomAcquisitionSummary
{
	std::string label;
	size_t sliceCount = 0;
	unsigned int rows = 0;
	unsigned int columns = 0;
	std::array<double, 6> orientation{};         // row direction (0-2), column direction (3-5)
	std::array<double, 3> originMm{};            // Image Position of the first sorted slice
	std::array<double, 3> sliceStepVectorMm{};   // average position step from one slice to the next
	double rowSpacingMm = 0.0;                   // distance between rows (along the column direction)
	double columnSpacingMm = 0.0;                // distance between columns (along the row direction)
	double minimumSliceSpacingMm = 0.0;
	double meanSliceSpacingMm = 0.0;
	double maximumSliceSpacingMm = 0.0;
	bool hasRegularSliceSpacing = false;
	bool hasConsistentGeometry = false;          // true = safe to stack into a regular volume
	size_t duplicatePositionCount = 0;
	size_t multiFrameInstanceCount = 0;
	std::vector<std::filesystem::path> orderedFiles;
};

struct DicomFolderInspection
{
	std::vector<DicomAcquisitionSummary> acquisitions;
	size_t unreadableFiles = 0;
	size_t nonCtFiles = 0;
};

// Air is -1000 HU by definition of the Hounsfield scale. Pixel padding (the
// area outside the scanner's circular reconstruction field of view) is
// replaced by this value when a slice is decoded.
constexpr float kAirHu = -1000.f;

// Pixel Padding Value (0028,0120) and Pixel Padding Range Limit (0028,0121),
// converted to HU (stored value x slope + intercept).
struct DicomPaddingInfo
{
	bool hasPaddingValue = false;
	double paddingValueHu = 0.0;
	bool hasPaddingRange = false;
	double paddingLimitHu = 0.0;
};

// One decoded 2D slice, in modality values (HU for CT). Padding pixels
// already hold kAirHu.
struct DicomSlicePixels
{
	unsigned int rows = 0;
	unsigned int columns = 0;
	double windowCenter = 0.0;
	double windowWidth = 0.0;
	bool monochrome1 = false;
	std::vector<float> modalityValues;
	DicomPaddingInfo padding;
	size_t paddingPixelCount = 0;      // pixels replaced by air
	bool hasNonPaddingPixels = false;
	double minimumValue = 0.0;         // value range of the non-padding pixels
	double maximumValue = 0.0;
};

// The assembled 3D volume, stored as (column, row, slice) with column fastest.
struct DicomVolume
{
	unsigned int width = 0;
	unsigned int height = 0;
	unsigned int depth = 0;
	std::array<double, 3> originMm{};
	std::array<double, 6> orientation{};
	std::array<double, 3> sliceStepVectorMm{};
	double rowSpacingMm = 0.0;     // Pixel Spacing[0]: distance BETWEEN ROWS, i.e. along y (the column direction)
	double columnSpacingMm = 0.0;  // Pixel Spacing[1]: distance between columns, i.e. along x (the row direction)
	double minimumValue = 0.0;         // value range of the non-padding voxels
	double maximumValue = 0.0;
	bool hasNonPaddingVoxels = false;
	std::vector<float> modalityValues; // padding voxels already hold kAirHu
	DicomPaddingInfo padding;          // taken from the first slice
	size_t paddingVoxelCount = 0;      // voxels replaced by air
};

// Loads a CT series: scan a folder -> group slices into acquisitions -> sort
// them in space -> decode pixels to HU -> stack them into a volume.
class DicomLoader
{
public:
	static bool inspectFolder(
		const std::filesystem::path& folderPath,
		DicomFolderInspection& inspection,
		std::string& errorMessage);

	static bool decodeMonochromeSlice(
		const std::filesystem::path& filePath,
		DicomSlicePixels& slice,
		std::string& errorMessage);

	static bool assembleVolume(
		const DicomAcquisitionSummary& acquisition,
		DicomVolume& volume,
		std::string& errorMessage);
};
