#include "material.h"

#include "application.h"

#include <istream>
#include <fstream>
#include <algorithm>


VolumeMaterial::VolumeMaterial(glm::vec4 color)
{
	this->color = color;
	this->shader = Shader::Get("res/shaders/basic.vs", "res/shaders/homogeneous.fs");
	this->vdbShader = this->shader;
	this->dicomShader = Shader::Get("res/shaders/basic.vs", "res/shaders/dicom_volume.fs");
	loadVDB("res/3D textures/bunny_cloud.vdb");
}

VolumeMaterial::~VolumeMaterial() {}

void VolumeMaterial::setUniforms(Camera* camera, glm::mat4 model)
{
	// compute camera position in local coordinates
	glm::mat4 inverseModel = glm::inverse(model);
	glm::vec4 temp = glm::vec4(camera->eye, 1.0);
	temp = inverseModel * temp;
	glm::vec3 local_camera_pos = glm::vec3(temp.x / temp.w, temp.y / temp.w, temp.z / temp.w);

	// Upload node uniforms
	this->shader->setUniform("u_viewprojection", camera->viewprojection_matrix);
	this->shader->setUniform("u_camera_position", camera->eye);
	this->shader->setUniform("u_model", model);

	this->shader->setUniform("u_background_color", Application::instance->background_color);
	this->shader->setUniform("u_abs_coeff", this->abs_coeff);
	this->shader->setUniform("u_scat_coeff", this->scat_coeff);
	this->shader->setUniform("u_local_camera_position", local_camera_pos);
	this->shader->setUniform("u_step_size",
		this->dicomMode ? this->dicomStepSize : this->step_size);
	this->shader->setUniform("u_emission_color", glm::vec3(this->color.x, this->color.y, this->color.z));
	if (this->dicomMode)
	{
		this->shader->setUniform("u_volume_texture", 0);
		this->shader->setUniform("u_padding_texture", 1);
		this->shader->setUniform("u_window_center", this->dicomWindowCenter);
		this->shader->setUniform("u_window_width", this->dicomWindowWidth);
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_3D, this->dicomIntensityTexture);
		glActiveTexture(GL_TEXTURE1);
		glBindTexture(GL_TEXTURE_3D, this->dicomPaddingTexture);
		glActiveTexture(GL_TEXTURE0);
	}
	else
	{
		this->shader->setUniform("u_volume_texture", this->texture, 0);
	}
	this->shader->setUniform("u_g", this->g);
	Application::instance->light_list[0]->setUniforms(this->shader, model);
}

void VolumeMaterial::render(Mesh* mesh, glm::mat4 model, Camera* camera)
{
	if (mesh && this->shader) {
		// Enable shader
		this->shader->enable();

		// Upload uniforms
		shader->setUniform("u_aabb_min", mesh->aabb_min);
		shader->setUniform("u_aabb_max", mesh->aabb_max);
		setUniforms(camera, model);

		// Do the draw call
		mesh->render(GL_TRIANGLES);

		this->shader->disable();
	}
}

void VolumeMaterial::renderInMenu()
{

	const char* shader_names[] = {
		"Task 1: Homogeneous Volume",
		"Task 2: Heterogeneous Volume",
		"Task 3: Emission-Absorption Model",
		"Lab 4: Scattering"
	};

	if (!this->dicomMode &&
		ImGui::Combo("Shader Type", &shader_index, shader_names, IM_ARRAYSIZE(shader_names))) {
		switch (shader_index) {
		case 0:
			this->vdbShader = Shader::Get("res/shaders/basic.vs", "res/shaders/homogeneous.fs");
			break;
		case 1:
			this->vdbShader = Shader::Get("res/shaders/basic.vs", "res/shaders/heterogeneous.fs");
			break;

		case 2:
			this->vdbShader = Shader::Get("res/shaders/basic.vs", "res/shaders/emissionabsorption.fs");
			break;
		case 3:
			this->vdbShader = Shader::Get("res/shaders/basic.vs", "res/shaders/scattering.fs");
			break;
		}
		this->shader = this->vdbShader;
	}

	ImGui::Text("Material Type: %s", std::string("Volume").c_str());
	if (this->dicomMode)
		ImGui::Text("Active source: DICOM CT (absorption-only, windowed density)");
	else
		ImGui::Text("Active source: VDB");
	ImGui::SliderFloat("Absorption coefficient", &abs_coeff, 0.0, 5.0);
	if (this->dicomMode)
		ImGui::SliderFloat("DICOM step size", &this->dicomStepSize, 0.001f, 0.1f);
	else
		ImGui::SliderFloat("Step size", &step_size, 0.001f, 2.f);
	// The DICOM shader is absorption-only, so emission/scattering controls only
	// apply to the VDB shaders.
	if (!this->dicomMode && shader_index == 2) {
		ImGui::ColorEdit3("Emissive color", (float*)&this->color);
	}
	if (!this->dicomMode && shader_index == 3) {
		ImGui::ColorEdit3("Emissive color", (float*)&this->color);
		ImGui::SliderFloat("Scattering coefficient", &scat_coeff, 0.0, 5.0);
		ImGui::SliderFloat("Isotropy", &g, -1.0, 1.0);
	}
}

void VolumeMaterial::useDicomVolume(GLuint intensityTexture, GLuint paddingTexture,
	float windowCenter, float windowWidth, float stepSize)
{
	this->dicomIntensityTexture = intensityTexture;
	this->dicomPaddingTexture = paddingTexture;
	this->dicomWindowCenter = windowCenter;
	this->dicomWindowWidth = std::max(1.f, windowWidth);
	this->dicomStepSize = stepSize;
	this->dicomMode = true;
	this->shader = this->dicomShader;
}

void VolumeMaterial::useVdbVolume()
{
	this->dicomMode = false;
	this->shader = this->vdbShader;
	this->dicomIntensityTexture = 0;
	this->dicomPaddingTexture = 0;
}

void VolumeMaterial::loadVDB(std::string file_path)
{
	easyVDB::OpenVDBReader* vdbReader = new easyVDB::OpenVDBReader();
	vdbReader->read(file_path);

	// now, read the grid from the vdbReader and store the data in a 3D texture
	estimate3DTexture(vdbReader);
}

void VolumeMaterial::estimate3DTexture(easyVDB::OpenVDBReader* vdbReader)
{
	int resolution = 128;
	float radius = 2.0;

	int convertedGrids = 0;
	int convertedVoxels = 0;

	int totalGrids = vdbReader->gridsSize;
	int totalVoxels = totalGrids * pow(resolution, 3);

	float resolutionInv = 1.0f / resolution;
	int resolutionPow2 = pow(resolution, 2);
	int resolutionPow3 = pow(resolution, 3);

	// read all grids data and convert to texture
	for (unsigned int i = 0; i < totalGrids; i++) {
		easyVDB::Grid& grid = vdbReader->grids[i];
		float* data = new float[resolutionPow3];
		memset(data, 0, sizeof(float) * resolutionPow3);

		// Bbox
		easyVDB::Bbox bbox = easyVDB::Bbox();
		bbox = grid.getPreciseWorldBbox();
		glm::vec3 target = bbox.getCenter();
		glm::vec3 size = bbox.getSize();
		glm::vec3 step = size * resolutionInv;

		grid.transform->applyInverseTransformMap(step);
		target = target - (size * 0.5f);
		grid.transform->applyInverseTransformMap(target);
		target = target + (step * 0.5f);

		int x = 0;
		int y = 0;
		int z = 0;

		for (unsigned int j = 0; j < resolutionPow3; j++) {
			int baseX = x;
			int baseY = y;
			int baseZ = z;
			int baseIndex = baseX + baseY * resolution + baseZ * resolutionPow2;

			float value = grid.getValue(target);

			int cellBleed = radius;

			if (cellBleed) {
				for (int sx = -cellBleed; sx < cellBleed; sx++) {
					for (int sy = -cellBleed; sy < cellBleed; sy++) {
						for (int sz = -cellBleed; sz < cellBleed; sz++) {
							if (x + sx < 0.0 || x + sx >= resolution ||
								y + sy < 0.0 || y + sy >= resolution ||
								z + sz < 0.0 || z + sz >= resolution) {
								continue;
							}

							int targetIndex = baseIndex + sx + sy * resolution + sz * resolutionPow2;

							float offset = std::max(0.0, std::min(1.0, 1.0 - std::hypot(sx, sy, sz) / (radius / 2.0)));
							float dataValue = offset * value * 255.f;

							data[targetIndex] += dataValue;
							data[targetIndex] = std::min((float)data[targetIndex], 255.f);
						}
					}
				}
			}
			else {
				float dataValue = value * 255.f;

				data[baseIndex] += dataValue;
				data[baseIndex] = std::min((float)data[baseIndex], 255.f);
			}

			convertedVoxels++;

			if (z >= resolution) {
				break;
			}

			x++;
			target.x += step.x;

			if (x >= resolution) {
				x = 0;
				target.x -= step.x * resolution;

				y++;
				target.y += step.y;
			}

			if (y >= resolution) {
				y = 0;
				target.y -= step.y * resolution;

				z++;
				target.z += step.z;
			}

			// yield
		}

		// now we create the texture with the data
		// use this: https://www.khronos.org/opengl/wiki/OpenGL_Type
		// and this: https://registry.khronos.org/OpenGL-Refpages/gl4/html/glTexImage3D.xhtml
		this->texture = new Texture();
		this->texture->create3D(resolution, resolution, resolution, GL_RED, GL_FLOAT, false, data, GL_R8);
    }
}

FlatMaterial::FlatMaterial(glm::vec4 color)
{
	this->color = color;
	this->shader = Shader::Get("res/shaders/basic.vs", "res/shaders/flat.fs");
}

FlatMaterial::~FlatMaterial() { }

void FlatMaterial::setUniforms(Camera* camera, glm::mat4 model)
{
	// Upload node uniforms
	this->shader->setUniform("u_viewprojection", camera->viewprojection_matrix);
	this->shader->setUniform("u_camera_position", camera->eye);
	this->shader->setUniform("u_model", model);

	this->shader->setUniform("u_color", this->color);
}

void FlatMaterial::render(Mesh* mesh, glm::mat4 model, Camera* camera)
{
	if (mesh && this->shader) {
		// Enable shader
		this->shader->enable();

		// Upload uniforms
		setUniforms(camera, model);

		// Do the draw call
		mesh->render(GL_TRIANGLES);

		this->shader->disable();
	}
}

void FlatMaterial::renderInMenu()
{
	ImGui::Text("Material Type: %s", std::string("Flat").c_str());

	ImGui::ColorEdit3("Color", (float*)&this->color);
}

WireframeMaterial::WireframeMaterial()
{
	this->color = glm::vec4(1.f);
	this->shader = Shader::Get("res/shaders/basic.vs", "res/shaders/flat.fs");
}

WireframeMaterial::~WireframeMaterial() { }

void WireframeMaterial::render(Mesh* mesh, glm::mat4 model, Camera* camera)
{
	if (this->shader && mesh)
	{
		glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
		glDisable(GL_CULL_FACE);

		// Enable shader
		this->shader->enable();

		// Upload material specific uniforms
		setUniforms(camera, model);

		// Do the draw call
		mesh->render(GL_TRIANGLES);

		glEnable(GL_CULL_FACE);
		glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
	}
}

StandardMaterial::StandardMaterial(glm::vec4 color)
{
	this->color = color;
	this->base_shader = Shader::Get("res/shaders/basic.vs", "res/shaders/basic.fs");
	this->normal_shader = Shader::Get("res/shaders/basic.vs", "res/shaders/normal.fs");
	this->shader = this->base_shader;
}

StandardMaterial::~StandardMaterial() { }

void StandardMaterial::setUniforms(Camera* camera, glm::mat4 model)
{
	// Upload node uniforms
	this->shader->setUniform("u_viewprojection", camera->viewprojection_matrix);
	this->shader->setUniform("u_camera_position", camera->eye);
	this->shader->setUniform("u_model", model);

	this->shader->setUniform("u_color", this->color);

	if (this->texture) {
		this->shader->setUniform("u_texture", this->texture, 0);
	}
}

void StandardMaterial::render(Mesh* mesh, glm::mat4 model, Camera* camera)
{
	bool first_pass = true;
	if (mesh && this->shader)
	{
		// Enable shader
		this->shader->enable();

		// Multi pass render
		int num_lights = (int)Application::instance->light_list.size();
		for (int nlight = -1; nlight < num_lights; nlight++)
		{
			if (nlight == -1) { nlight++; } // hotfix

			// Upload uniforms
			setUniforms(camera, model);

			// Upload light uniforms
			if (!first_pass) {
				glBlendFunc(GL_SRC_ALPHA, GL_ONE);
				glDepthFunc(GL_LEQUAL);
			}
			this->shader->setUniform("u_ambient_light", Application::instance->ambient_light * (float)first_pass);

			if (num_lights > 0) {
				Light* light = Application::instance->light_list[nlight];
				light->setUniforms(this->shader, model);
			}
			else {
				// Set some uniforms in case there is no light
				this->shader->setUniform("u_light_intensity", 1.f);
				this->shader->setUniform("u_light_shininess", 1.f);
				this->shader->setUniform("u_light_color", glm::vec4(0.f));
			}

			// Do the draw call
			mesh->render(GL_TRIANGLES);
            
			first_pass = false;
		}

		// Disable shader
		this->shader->disable();
	}
}

void StandardMaterial::renderInMenu()
{
	ImGui::Text("Material Type: %s", std::string("Standard").c_str());

	if (ImGui::Checkbox("Show Normals", &this->show_normals)) {
		if (this->show_normals) {
			this->shader = this->normal_shader;
		}
		else {
			this->shader = this->base_shader;
		}
	}

	if (!this->show_normals) ImGui::ColorEdit3("Color", (float*)&this->color);
}