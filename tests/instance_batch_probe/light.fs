#version 330 core
in vec2 world;
flat in vec3 tint;
flat in float self_only;
uniform sampler2D u_band_mask;
uniform vec4 u_band_space;
out vec4 frag;
void main() {
    vec2 uv = (world - u_band_space.xy) / u_band_space.zw;
    float coverage = self_only > 0.0 ? texture(u_band_mask, uv).r : 1.0;
    frag = vec4(tint * coverage, 1.0);
}
