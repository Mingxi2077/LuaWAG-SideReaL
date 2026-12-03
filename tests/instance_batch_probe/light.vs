#version 330 core
layout(location=0) in vec2 corner;
layout(location=1) in vec2 center;
layout(location=2) in vec2 extent;
layout(location=3) in vec4 color;
layout(location=7) in float flags;
uniform vec4 u_light_space;
out vec2 world;
flat out vec3 tint;
flat out float self_only;
void main() {
    world = center + (corner - 0.5) * extent;
    vec2 uv = (world - u_light_space.xy) / u_light_space.zw;
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
    tint = color.rgb;
    self_only = flags;
}
