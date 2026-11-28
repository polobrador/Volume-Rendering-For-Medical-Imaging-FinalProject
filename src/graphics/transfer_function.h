#pragma once

#include <glm/vec3.hpp>

#include <string>
#include <vector>

// The transfer function maps each CT value (HU) to an absorption coefficient
// sigma (per mm). It is defined as a small list of tissue classes and turned
// into a lookup table on the CPU; the shader samples that table as a 1D texture.
//
// Pure CPU code: the OpenGL texture lives in VolumeMaterial.

struct TissueClass
{
	std::string name;
	float minHu = 0.f;        // inclusive
	float maxHu = 0.f;        // inclusive
	glm::vec3 color{ 1.f };   // stored for a later coloured X-ray step; NOT used by the renderer yet
	float sigmaPerMm = 0.f;   // absorption coefficient when the class is visible
	bool visible = true;      // hidden class = sigma 0, which isolates the other structures
};

// HU range covered by the lookup table: one entry per HU from -1024 to 3071.
constexpr int kTransferFunctionMinHu = -1024;
constexpr int kTransferFunctionEntries = 4096;

// Defaults for a contrast-enhanced torso CT. Air (below -900 HU) and the gap
// -499..-151 HU are not covered and get sigma 0.
std::vector<TissueClass> defaultTissueClasses();

// Builds the table: entry i is the HU value (kTransferFunctionMinHu + i) and
// holds the sigma of the FIRST visible class whose range contains that HU
// (if ranges overlap, the earlier class in the list wins), or 0 if no visible
// class covers it.
std::vector<float> buildLookupTable(const std::vector<TissueClass>& classes);
