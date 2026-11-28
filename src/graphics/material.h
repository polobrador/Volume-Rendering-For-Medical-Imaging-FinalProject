#pragma once

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <glm/matrix.hpp>

#include "../framework/camera.h"
#include "mesh.h"
#include "texture.h"
#include "shader.h"
#include "transfer_function.h"

#include <string>
#include <vector>

class Material {
public:

	Shader* shader = NULL;
	Texture* texture = NULL;
	glm::vec4 color;

	virtual void setUniforms(Camera* camera, glm::mat4 model) = 0;
	virtual void render(Mesh* mesh, glm::mat4 model, Camera* camera) = 0;
	virtual void renderInMenu() = 0;
};

class VolumeMaterial : public Material {
public:

	VolumeMaterial(glm::vec4 color = glm::vec4(1.f));
	~VolumeMaterial();

	// Transfer function: tissue classes (HU range -> sigma per mm). Edit them,
	// then set transferFunctionDirty; the lookup texture is rebuilt on the next draw.
	std::vector<TissueClass> tissueClasses = defaultTissueClasses();
	bool transferFunctionDirty = true;
	// Multiplies every class's sigma (1 = the sigma values as listed).
	float globalAbsorptionScale = 1.f;
	// Error from building/uploading the lookup texture; shown in the GUI.
	std::string transferFunctionStatus;
	// Ray-marching step length in mm (patient space).
	float stepMm = 0.5f;
	// Half edge vectors of the volume in mm: columns of the local-to-mm matrix L.
	glm::vec3 halfAxisXMm = glm::vec3(1.f);
	glm::vec3 halfAxisYMm = glm::vec3(1.f);
	glm::vec3 halfAxisZMm = glm::vec3(1.f);
	// 0 means no CT volume is loaded; the volume is then not drawn.
	GLuint ctVolumeTexture = 0;

	void setUniforms(Camera* camera, glm::mat4 model) override;
	void render(Mesh* mesh, glm::mat4 model, Camera* camera) override;
	void useDicomVolume(GLuint ctVolumeTexture, float stepMm,
		const glm::vec3& halfAxisXMm, const glm::vec3& halfAxisYMm, const glm::vec3& halfAxisZMm);
	void clearDicomVolume();

	void renderInMenu() override;

private:
	// 1D GL_R32F lookup texture (kTransferFunctionEntries texels), owned here.
	GLuint transferFunctionTexture = 0;
	void uploadTransferFunction();
};

class FlatMaterial : public Material {
public:

	FlatMaterial(glm::vec4 color = glm::vec4(1.f));
	~FlatMaterial();

	void setUniforms(Camera* camera, glm::mat4 model);
	void render(Mesh* mesh, glm::mat4 model, Camera* camera);
	void renderInMenu();
};

class WireframeMaterial : public FlatMaterial {
public:

	WireframeMaterial();
	~WireframeMaterial();

	void render(Mesh* mesh, glm::mat4 model, Camera* camera);
};

class StandardMaterial : public Material {
public:

	bool first_pass = false;

	bool show_normals = false;
	Shader* base_shader = NULL;
	Shader* normal_shader = NULL;

	StandardMaterial(glm::vec4 color = glm::vec4(1.f));
	~StandardMaterial();

	void setUniforms(Camera* camera, glm::mat4 model);
	void render(Mesh* mesh, glm::mat4 model, Camera* camera);
	void renderInMenu();
};