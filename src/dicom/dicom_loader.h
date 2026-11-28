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

// One decoded 2D slice, in modality values (HU for CT).
struct DicomSlicePixels
{
	unsigned int rows = 0;
	unsigned int columns = 0;
	double windowCenter = 0.0;
	double windowWidth = 0.0;
	bool monochrome1 = false;
	std::vector<float> modalityValues;
	std::vector<unsigned char> paddingMask;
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
	double rowSpacingMm = 0.0;
	double columnSpacingMm = 0.0;
	double minimumValue = 0.0;
	double maximumValue = 0.0;
	bool hasNonPaddingVoxels = false;
	std::vector<float> modalityValues;
	std::vector<unsigned char> paddingMask;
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
