#version 330 core

// Absorption-only ray marcher for CT volumes.
// The scene has no light sources driving the CT, so the volume neither emits nor
// scatters light: each ray only attenuates the background (Beer-Lambert law),
// similar to an X-ray projection:
//     pixel = background * exp(-sum(sigma * stepLengthMm))
// All lengths in that sum are in millimetres of patient space, so the result
// does not depend on the voxel shape, the volume's proportions or the view direction.
// sigma comes from the transfer function: a 1D RGBA lookup texture HU -> (colour, sigma
// per mm). This X-ray mode reads only .a (sigma); the colour is used by the extra
// emission-absorption mode (dicom_emission_absorption.fs).
//
// SHARED CODE: from "in vec3 v_position" to "end of shared code above main()", and
// the ray setup at the start of main() up to "end of shared ray setup", are identical
// in dicom_emission_absorption.fs. Keep them in sync (our framework has no GLSL
// #include, so this small duplication is accepted).

in vec3 v_position;

uniform vec3 u_background_color;
uniform vec3 u_aabb_min;
uniform vec3 u_aabb_max;
uniform vec3 u_local_camera_position;
uniform float u_step_mm;             // ray step length in mm
// Half edge vectors of the volume in mm = columns of L, the local-to-mm matrix.
// The proxy cube spans -1..1, so a local vector d has length |L * d| mm.
uniform vec3 u_half_axis_x_mm;
uniform vec3 u_half_axis_y_mm;
uniform vec3 u_half_axis_z_mm;
// CT values in HU; padding outside the scan's field of view is already air (-1000 HU).
uniform sampler3D u_volume_texture;
// Transfer function: texel i holds (colour, sigma per mm) for HU = u_tf_min_hu + i.
uniform sampler1D u_transfer_function;
uniform float u_tf_min_hu;           // -1024
uniform float u_tf_entries;          // 4096
uniform float u_global_absorption_scale;

out vec4 FragColor;

vec2 intersectAABB(vec3 rayOrigin, vec3 rayDir, vec3 boxMin, vec3 boxMax)
{
    vec3 tMin = (boxMin - rayOrigin) / rayDir;
    vec3 tMax = (boxMax - rayOrigin) / rayDir;
    vec3 t1 = min(tMin, tMax);
    vec3 t2 = max(tMin, tMax);
    return vec2(max(max(t1.x, t1.y), t1.z), min(min(t2.x, t2.y), t2.z));
}

// HU -> transfer function texel: rgb = class colour, a = sigma (per mm, unscaled).
// The +0.5 puts each whole HU on the centre of its texel (texel i spans
// [i, i+1) / entries); with NEAREST filtering this rounds HU to the nearest
// integer. Values outside -1024..3071 clamp to the end texels.
vec4 lookupTransferFunction(float hu)
{
    float u = (hu - u_tf_min_hu + 0.5) / u_tf_entries;
    return texture(u_transfer_function, u);
}
// ---- end of shared code above main() ----

void main()
{
    vec3 rayOrigin = u_local_camera_position;
    vec3 rayDir = normalize(v_position - rayOrigin);
    vec2 hit = intersectAABB(rayOrigin, rayDir, u_aabb_min, u_aabb_max);
    float entryDist = max(hit.x, 0.0);
    float exitDist = hit.y;
    if (exitDist <= entryDist)
        discard;

    // How many mm one local unit along this ray is. It differs per direction
    // because voxels and the volume are not cubes (e.g. 0.9 x 0.9 x 2.5 mm voxels).
    mat3 localToMm = mat3(u_half_axis_x_mm, u_half_axis_y_mm, u_half_axis_z_mm);
    float mmPerLocalUnit = length(localToMm * rayDir);
    float stepMm = max(u_step_mm, 0.01);
    float stepLocal = stepMm / mmPerLocalUnit;   // the same physical step, in local units
    // ---- end of shared ray setup ----

    float opticalThickness = 0.0;
    float rayMarch = entryDist + 0.5 * stepLocal;
    while (rayMarch < exitDist)
    {
        vec3 samplePosition = rayOrigin + rayMarch * rayDir;
        vec3 uvw = (samplePosition - u_aabb_min) / (u_aabb_max - u_aabb_min);
        // Post-classification: the HU value is interpolated first (trilinear
        // GL_LINEAR 3D texture), then classified by the transfer function.
        float hu = texture(u_volume_texture, uvw).r;
        float sigma = lookupTransferFunction(hu).a * u_global_absorption_scale;   // X-ray: only .a
        opticalThickness += sigma * stepMm;
        // Once less than 1% of the background survives, further samples
        // cannot visibly change the pixel.
        if (opticalThickness > 4.6052) // -ln(0.01)
            break;
        rayMarch += stepLocal;
    }

    float transmittance = exp(-opticalThickness);
    FragColor = vec4(u_background_color * transmittance, 1.0);
}
