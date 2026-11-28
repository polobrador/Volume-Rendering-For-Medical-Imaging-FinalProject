#pragma once

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cstddef>
#include <string>
#include <vector>

// The transfer function maps each CT value (HU) to an absorption coefficient
// sigma (per mm). It is defined as a small list of tissue classes and turned
// into a lookup table on the CPU; the shader samples that table as a 1D texture.
//
// Pure CPU code: the OpenGL texture lives in VolumeMaterial.

struct TissueClass
{
	std::string name;         // fixed; presets find classes by name
	int minHu = 0;            // inclusive, whole HU
	int maxHu = 0;            // inclusive, whole HU
	glm::vec3 color{ 1.f };   // emitted colour in emission-absorption mode (and the GUI
	                          // histogram bands); X-ray mode ignores it
	float sigmaPerMm = 0.f;   // absorption coefficient when the class is visible
	bool visible = true;      // hidden class = sigma 0, which isolates the other structures
};

// HU range covered by the lookup table: one entry per HU from -1024 to 3071.
constexpr int kTransferFunctionMinHu = -1024;
constexpr int kTransferFunctionEntries = 4096;
constexpr int kTransferFunctionMaxHu = kTransferFunctionMinHu + kTransferFunctionEntries - 1;

// Defaults for a contrast-enhanced torso CT. Air (below -900 HU) and the gap
// -499..-151 HU are not covered and get sigma 0.
std::vector<TissueClass> defaultTissueClasses();

// Builds the RGBA table: entry i is the HU value (kTransferFunctionMinHu + i):
// rgb = colour and a = sigma (per mm) of the FIRST visible class whose range contains that HU
// (if ranges overlap, the earlier class in the list wins), or 0 if no visible
// class covers it (then rgba = 0). X-ray mode reads only .a.
std::vector<glm::vec4> buildLookupTable(const std::vector<TissueClass>& classes);

// HU histogram: 256 bins of 16 HU over -1024..3071 (each bin covers exactly
// 16 lookup-table entries). Values outside the range go into the first/last bin.
constexpr int kHistogramBinHu = 16;
constexpr int kHistogramBins = kTransferFunctionEntries / kHistogramBinHu;

// Counts the volume's voxels per bin. paddingVoxelCount voxels were stored as
// air (-1000 HU) by the loader; they are subtracted from that bin so the air
// peak shows only real air.
std::vector<size_t> computeHuHistogram(const std::vector<float>& huValues, size_t paddingVoxelCount);

// Presets set the visibility and sigma of the default classes (found by name)
// (not the colours, not the absorption scale). They never change the HU ranges, except
// ResetToDefaults, which restores the default classes completely (incl. colours).
enum class TransferFunctionPreset
{
	AllTissues,
	BoneOnly,
	BoneAndVessels,
	Lungs,
	OrgansSoftTissue,
	ResetToDefaults
};

void applyPreset(TransferFunctionPreset preset, std::vector<TissueClass>& classes);
