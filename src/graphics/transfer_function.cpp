#include "transfer_function.h"

#include <algorithm>
#include <cmath>

std::vector<TissueClass> defaultTissueClasses()
{
	// sigma values (per mm) are chosen for visibility, not physical accuracy:
	// ~230 mm of soft tissue front to back x 0.003/mm = 0.69 optical thickness
	// -> transmittance exp(-0.69) = 0.50 (mid grey). The other classes keep the
	// same ratios to soft tissue (lung 0.1x, fat 0.3x, vessels 4x, bone 8x);
	// bone is exaggerated (physically about 2-2.5x) so the skeleton stands out.
	return {
		//  name               min HU  max HU  color (GUI bands only)        sigma/mm  visible
		{ "Lung",              -900,   -500,   glm::vec3(0.9f, 0.7f, 0.7f), 0.0003f,  true },
		{ "Fat",               -150,    -50,   glm::vec3(1.0f, 0.9f, 0.5f), 0.0009f,  true },
		{ "Soft tissue",        -49,    149,   glm::vec3(0.9f, 0.5f, 0.4f), 0.0030f,  true },
		{ "Contrast vessels",   150,    299,   glm::vec3(0.9f, 0.1f, 0.1f), 0.0120f,  true },
		{ "Bone",               300,   3071,   glm::vec3(1.0f, 1.0f, 0.9f), 0.0240f,  true },
	};
}

std::vector<float> buildLookupTable(const std::vector<TissueClass>& classes)
{
	std::vector<float> table(kTransferFunctionEntries, 0.f);
	for (int index = 0; index < kTransferFunctionEntries; ++index)
	{
		const int hu = kTransferFunctionMinHu + index;
		for (const TissueClass& tissue : classes)
		{
			// Hidden classes are skipped, so their range stays sigma 0
			// (unless a later visible class overlaps it).
			if (tissue.visible && hu >= tissue.minHu && hu <= tissue.maxHu)
			{
				table[index] = tissue.sigmaPerMm;   // first visible match wins
				break;
			}
		}
	}
	return table;
}

namespace
{
	int histogramBin(double hu)
	{
		const int bin = static_cast<int>(std::floor((hu - kTransferFunctionMinHu) / kHistogramBinHu));
		return std::clamp(bin, 0, kHistogramBins - 1);
	}
}

std::vector<size_t> computeHuHistogram(const std::vector<float>& huValues, size_t paddingVoxelCount)
{
	std::vector<size_t> counts(kHistogramBins, 0);
	for (float hu : huValues)
		++counts[histogramBin(hu)];

	// Padding voxels hold -1000 HU (air); remove them so the air bin counts real air.
	size_t& airBin = counts[histogramBin(-1000.0)];
	airBin -= std::min(airBin, paddingVoxelCount);
	return counts;
}

namespace
{
	// Sets one class by name; classes not mentioned keep their values.
	void setClass(std::vector<TissueClass>& classes, const char* name, bool visible, float sigmaPerMm)
	{
		for (TissueClass& tissue : classes)
		{
			if (tissue.name == name)
			{
				tissue.visible = visible;
				tissue.sigmaPerMm = sigmaPerMm;
			}
		}
	}

	void hideAll(std::vector<TissueClass>& classes)
	{
		for (TissueClass& tissue : classes)
			tissue.visible = false;
	}
}

void applyPreset(TransferFunctionPreset preset, std::vector<TissueClass>& classes, float& globalAbsorptionScale)
{
	// All presets use scale 1, so the sigma values below are the whole story.
	// Path-length reasoning (transmittance = exp(-sigma * mm)) is in Agent_Timeline.md.
	globalAbsorptionScale = 1.f;
	switch (preset)
	{
	case TransferFunctionPreset::ResetToDefaults:
		classes = defaultTissueClasses();   // also restores the HU ranges
		break;
	case TransferFunctionPreset::AllTissues:
		// Visibility and sigma of the defaults, but keep the current HU ranges.
		for (const TissueClass& tissue : defaultTissueClasses())
			setClass(classes, tissue.name.c_str(), tissue.visible, tissue.sigmaPerMm);
		break;
	case TransferFunctionPreset::BoneOnly:
		hideAll(classes);
		setClass(classes, "Bone", true, 0.0150f);              // spine 40 mm -> 0.6 -> 0.55
		break;
	case TransferFunctionPreset::BoneAndVessels:
		hideAll(classes);
		setClass(classes, "Bone", true, 0.0120f);              // spine 40 mm -> 0.48
		setClass(classes, "Contrast vessels", true, 0.0080f);  // aorta 25 mm -> 0.20
		break;
	case TransferFunctionPreset::Lungs:
		hideAll(classes);
		setClass(classes, "Lung", true, 0.0030f);              // 150 mm of lung -> 0.45 -> 0.64
		break;
	case TransferFunctionPreset::OrgansSoftTissue:
		hideAll(classes);
		setClass(classes, "Soft tissue", true, 0.0020f);       // 230 mm -> 0.46 -> 0.63
		setClass(classes, "Contrast vessels", true, 0.0020f);  // enhanced organs absorb like soft tissue
		break;
	}
}
