#include "material.h"

#include "application.h"

#include <istream>
#include <fstream>
#include <algorithm>


VolumeMaterial::VolumeMaterial(glm::vec4 color)
{
	this->color = color;
	this->shader = Shader::Get("res/shaders/basic.vs", "res/shaders/dicom_volume.fs");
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
	this->shader->setUniform("u_absorption_per_mm", this->absorptionPerMm);
	this->shader->setUniform("u_local_camera_position", local_camera_pos);
	this->shader->setUniform("u_step_mm", this->stepMm);
	this->shader->setUniform("u_half_axis_x_mm", this->halfAxisXMm);
	this->shader->setUniform("u_half_axis_y_mm", this->halfAxisYMm);
	this->shader->setUniform("u_half_axis_z_mm", this->halfAxisZMm);
	this->shader->setUniform("u_volume_texture", 0);
	this->shader->setUniform("u_window_center", this->dicomWindowCenter);
	this->shader->setUniform("u_window_width", this->dicomWindowWidth);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_3D, this->dicomIntensityTexture);
}

void VolumeMaterial::render(Mesh* mesh, glm::mat4 model, Camera* camera)
{
	// Nothing to draw until a CT volume has been uploaded.
	if (this->dicomIntensityTexture == 0)
		return;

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
	ImGui::Text("Material Type: %s", std::string("Volume").c_str());
	if (this->dicomIntensityTexture == 0)
		ImGui::Text("No CT volume loaded");
	else
		ImGui::Text("Active source: DICOM CT (absorption-only, windowed density)");
	ImGui::SliderFloat("Absorption (per mm)", &this->absorptionPerMm, 0.0001f, 0.05f, "%.4f",
		ImGuiSliderFlags_Logarithmic);
	ImGui::SliderFloat("Step size (mm)", &this->stepMm, 0.05f, 5.f, "%.2f",
		ImGuiSliderFlags_Logarithmic);
}

void VolumeMaterial::useDicomVolume(GLuint intensityTexture,
	float windowCenter, float windowWidth, float stepMm,
	const glm::vec3& halfAxisXMm, const glm::vec3& halfAxisYMm, const glm::vec3& halfAxisZMm)
{
	this->dicomIntensityTexture = intensityTexture;
	this->dicomWindowCenter = windowCenter;
	this->dicomWindowWidth = std::max(1.f, windowWidth);
	this->stepMm = stepMm;
	this->halfAxisXMm = halfAxisXMm;
	this->halfAxisYMm = halfAxisYMm;
	this->halfAxisZMm = halfAxisZMm;
}

void VolumeMaterial::clearDicomVolume()
{
	this->dicomIntensityTexture = 0;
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