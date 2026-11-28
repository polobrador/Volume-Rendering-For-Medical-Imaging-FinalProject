#include "transfer_function.h"

std::vector<TissueClass> defaultTissueClasses()
{
	// sigma values (per mm) are chosen for visibility, not physical accuracy:
	// ~230 mm of soft tissue front to back gives 0.23 optical thickness
	// (transmittance 0.79, light grey); bone is exaggerated (8x soft tissue,
	// physically about 2-2.5x) so the skeleton stands out clearly.
	return {
		//  name               min HU   max HU   color (unused yet)           sigma/mm  visible
		{ "Lung",              -900.f,  -500.f,  glm::vec3(0.9f, 0.7f, 0.7f), 0.0001f,  true },
		{ "Fat",               -150.f,   -50.f,  glm::vec3(1.0f, 0.9f, 0.5f), 0.0003f,  true },
		{ "Soft tissue",        -49.f,   149.f,  glm::vec3(0.9f, 0.5f, 0.4f), 0.0010f,  true },
		{ "Contrast vessels",   150.f,   299.f,  glm::vec3(0.9f, 0.1f, 0.1f), 0.0040f,  true },
		{ "Bone",               300.f,  3071.f,  glm::vec3(1.0f, 1.0f, 0.9f), 0.0080f,  true },
	};
}

std::vector<float> buildLookupTable(const std::vector<TissueClass>& classes)
{
	std::vector<float> table(kTransferFunctionEntries, 0.f);
	for (int index = 0; index < kTransferFunctionEntries; ++index)
	{
		const float hu = static_cast<float>(kTransferFunctionMinHu + index);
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
