#version 330 core
// Debug board light shader
layout(location = 0) in vec2 a_corner;
layout(location = 1) in vec2 a_center;
layout(location = 2) in vec2 a_size;
layout(location = 3) in vec4 a_color;
layout(location = 4) in float a_intensity;
layout(location = 5) in vec2 a_angle_spread;
layout(location = 6) in vec2 a_soft_falloff;
layout(location = 7) in float a_shape;

uniform mat3 u_pixel_to_ndc;
uniform vec4 u_light_space;
uniform vec2 u_mask_size;

out vec2 v_world;
flat out vec2 v_center;
flat out vec2 v_size;
flat out vec4 v_color;
flat out float v_intensity;
flat out vec2 v_soft_falloff;
flat out float v_shape;

void main() {
    vec2 p = a_center + (a_corner * 2.0 - 1.0) * (a_size * 0.5);

    // World -> light-map pixels. The map covers u_light_space,
    // not a hard-coded 1920x1080 world.
    vec2 uv = (p - u_light_space.xy) / u_light_space.zw;
    vec2 px = uv * u_mask_size;

    gl_Position = vec4((u_pixel_to_ndc * vec3(px, 1.0)).xy, 0.0, 1.0);
    v_world = p;
    v_center = a_center;
    v_size = a_size;
    v_color = a_color;
    v_intensity = a_intensity;
    v_soft_falloff = a_soft_falloff;
    v_shape = a_shape;
}
