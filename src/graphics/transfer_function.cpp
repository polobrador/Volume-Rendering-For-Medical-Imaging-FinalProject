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
		// Colours (emission-absorption mode only), anatomy-atlas convention, readable on
		// a dark background: lung light blue, fat yellow, soft tissue light red, contrast
		// vessels strong red (stand out from soft tissue), bone ivory (brightest).
		//  name               min HU  max HU  color                           sigma/mm  visible
		{ "Lung",              -900,   -500,   glm::vec3(0.60f, 0.75f, 1.00f), 0.0003f,  true },
		{ "Fat",               -150,    -50,   glm::vec3(1.00f, 0.85f, 0.40f), 0.0009f,  true },
		{ "Soft tissue",        -49,    149,   glm::vec3(0.90f, 0.55f, 0.50f), 0.0030f,  true },
		{ "Contrast vessels",   150,    299,   glm::vec3(0.85f, 0.10f, 0.10f), 0.0120f,  true },
		{ "Bone",               300,   3071,   glm::vec3(1.00f, 0.97f, 0.88f), 0.0240f,  true },
	};
}

std::vector<glm::vec4> buildLookupTable(const std::vector<TissueClass>& classes)
{
	std::vector<glm::vec4> table(kTransferFunctionEntries, glm::vec4(0.f));
	for (int index = 0; index < kTransferFunctionEntries; ++index)
	{
		const int hu = kTransferFunctionMinHu + index;
		for (const TissueClass& tissue : classes)
		{
			// Hidden classes are skipped, so their range stays sigma 0
			// (unless a later visible class overlaps it).
			if (tissue.visible && hu >= tissue.minHu && hu <= tissue.maxHu)
			{
				table[index] = glm::vec4(tissue.color, tissue.sigmaPerMm);   // first visible match wins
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

void applyPreset(TransferFunctionPreset preset, std::vector<TissueClass>& classes)
{
	// The caller resets the current render mode's absorption scale to its default
	// afterwards, so each preset gives a predictable result in both modes.
	// Path-length reasoning (transmittance = exp(-sigma * mm)) is in Agent_Timeline.md.
	switch (preset)
	{
	case TransferFunctionPreset::ResetToDefaults:
		classes = defaultTissueClasses();   // also restores the HU ranges and colours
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
