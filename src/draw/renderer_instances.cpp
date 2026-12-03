#include "draw/renderer.hpp"
#include "error/error.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

#if defined(WAG_HAVE_SDL3)
#include "draw/light/shader_util.hpp"
#include <SDL3/SDL_opengl.h>
#endif

namespace wag::draw {

namespace {

constexpr bool exact_float(double value) {
    constexpr double limit = std::numeric_limits<float>::max();
    return value >= -limit && value <= limit &&
           static_cast<double>(static_cast<float>(value)) == value;
}

// draw_image 先用 double 构造两端，转 float 世界坐标，再用 double 做视口变换。
constexpr bool instance_axis_matches(double scale, double translation, double offset, double extent,
                                     const float* positions, std::size_t count) {
    const double end_offset = offset + extent;
    if (!exact_float(scale) || !exact_float(translation) ||
        !exact_float(offset) || !exact_float(end_offset)) {
        return false;
    }
    const bool check_product = translation != 0.0 && scale != 1.0 && scale != -1.0;
    if (offset == 0.0 && !check_product) return true;

    for (std::size_t i = 0; i < count; ++i) {
        const double position = positions[2 * i];
        const double first = position + offset;
        const float last = static_cast<float>(first + extent);
        // 先加位置再加尺寸，与先合并两个偏移，即使偏移可表示也可能不同。
        if (offset != 0.0 && last != static_cast<float>(position + end_offset)) return false;
        // 有平移时，乘积须可精确表示，才能让分步乘加和 GPU 融合乘加一致。
        if (check_product && (!exact_float(static_cast<float>(first) * scale) ||
                              !exact_float(last * scale))) return false;
    }
    return true;
}

constexpr std::array<float, 4> instance_pixel_bounds(const space::transform& t, float x, float y,
                                                    double dx, double dy, float w, float h) {
    const double left = x + dx;
    const double top = y + dy;
    // draw_image 在应用 double 视口变换之前将四个逻辑角写入 float 顶点。
    const float x0 = static_cast<float>(left), y0 = static_cast<float>(top);
    const float x1 = static_cast<float>(left + w), y1 = static_cast<float>(top - h);
    return {static_cast<float>(t.apply_x(x0, y0)), static_cast<float>(t.apply_y(x0, y0)),
            static_cast<float>(t.apply_x(x1, y1)), static_cast<float>(t.apply_y(x1, y1))};
}

constexpr float far_x = 16777220.0f;
static_assert(instance_axis_matches(1, 0, 0, 4, &far_x, 1));
static_assert(!instance_axis_matches(1, -16777217.0, 0, 4, &far_x, 1));
static_assert(instance_pixel_bounds({.m02 = -16777217.0}, far_x, 8, 0, 0, 4, 4) ==
              std::array<float, 4>{3, 8, 7, 4});
static_assert(!instance_axis_matches(640.0 / 1920, 0, 0, 12, &far_x, 1));
static_assert(instance_pixel_bounds({.m00 = 640.0 / 1920}, 9, 2, 0, 0, 12, 4) ==
              std::array<float, 4>{3, 2, 7, -2});
// float 锚点与宽度的乘积在 double 中精确，若先转 float 会丢掉一个投影像素。
constexpr double anchor_offset = -(1.0 + 0x1p-23) * 16777218.0;
static_assert(!instance_axis_matches(0x1p22, 0, anchor_offset, 16777218, &far_x, 1));
static_assert(instance_pixel_bounds({.m00 = 0x1p22}, far_x, 0, anchor_offset, 0,
                                    16777218, 1)[0] == -1.0f);
constexpr float mixed_xy[] = {0, 0, 16777218, 0};
static_assert(!instance_axis_matches(1.5, -25165824, 0, 4, mixed_xy, 2));

} // namespace

void renderer::draw_instances(std::uint64_t image, std::int64_t layer, double z,
                              float width, float height, const float* xy,
                              std::size_t count) {
    reject_shader_state_("draw_instances");
    const auto invalid = [](std::string_view where, std::string_view got,
                            std::string_view want) {
        fail_boundary({error_class::boundary_validation, where, got, want, {}});
    };
    char detail[128];
    if ((!xy && count != 0) ||
        count > static_cast<std::size_t>(std::numeric_limits<gl_api::int_t>::max()) ||
        count > static_cast<std::size_t>(std::numeric_limits<gl_api::sizeiptr_t>::max()) /
                    (2 * sizeof(float))) {
        std::snprintf(detail, sizeof(detail), "count=%zu，xy=%s", count, xy ? "有效指针" : "nullptr");
        invalid("draw_instances 的位置区间", detail,
                "可读取的连续 x,y 对，数量与字节数可由 GL 表示");
    }
    if (!std::isfinite(z) || !std::isfinite(width) || !std::isfinite(height)) {
        invalid("draw_instances 的 z / width / height", "含非有限数", "有限实数");
    }
    gl_api::uint_t tex = 0;
    double tw = 1.0, th = 1.0, ax = 0.0, ay = 0.0;
    if (image != 0) {
        if (!image_texture_(image, tex, tw, th)) {
            std::snprintf(detail, sizeof(detail), "handle=%llu", static_cast<unsigned long long>(image));
            invalid("draw_instances 的 image", detail, "有效图片句柄，或 0 白纹理");
        }
        (void)image_anchor(image, ax, ay);
    }
    if (count == 0) return;
    const double left = -ax * width, top = ay * height;
    const double right = left + width, bottom = top - height;
    constexpr double limit = std::numeric_limits<float>::max();
    const double min_x = -limit - std::min(left, right);
    const double max_x = limit - std::max(left, right);
    const double min_y = -limit - std::min(top, bottom);
    const double max_y = limit - std::max(top, bottom);
    // 逐项路径也先校验完整区间，末项无效不会留下已入队的前缀。
    for (std::size_t i = 0; i < count; ++i) {
        const float x = xy[2 * i], y = xy[2 * i + 1];
        const bool valid_x = x >= min_x && x <= max_x;
        if (!valid_x || !(y >= min_y && y <= max_y)) {
            std::snprintf(detail, sizeof(detail), "第 %zu 项 %c=%g",
                          i + 1, valid_x ? 'y' : 'x', valid_x ? y : x);
            invalid("draw_instances 的位置", detail,
                    "锚点与四角均可表示为有限 float");
        }
    }

#if defined(WAG_HAVE_SDL3)
    const auto& t = transform_;
    if ((state_.vcolor_set && state_.vcolor != vertex_color_mode::mul) ||
        (state_.tex_alpha_set && state_.alpha != tex_alpha::normal) ||
        (state_.fog_set && state_.fog.enabled) || t.m01 != 0.0 || t.m10 != 0.0) {
        for (std::size_t i = 0; i < count; ++i) {
            draw_image(image, layer, z, xy[2 * i], xy[2 * i + 1], width, height);
        }
        return;
    }

    instance_batch batch{};
    batch.stream_begin = instance_stream_.size();
    batch.count = static_cast<gl_api::int_t>(count);
    batch.uv_end[0] = static_cast<float>(tw) * static_cast<float>(1.0 / tw);
    batch.uv_end[1] = static_cast<float>(th) * static_cast<float>(1.0 / th);
    batch.pixel_bounds = !instance_axis_matches(t.m00, t.m02, left, width, xy, count) ||
                         !instance_axis_matches(t.m11, t.m12, top, -height, xy + 1, count);
    const std::size_t components = batch.pixel_bounds ? 4 : 2;
    if (count > (instance_stream_.max_size() - batch.stream_begin) / components) {
        invalid("draw_instances 的位置区间", "段内累计字节数过大", "可寻址的实例缓冲范围");
    }
    if (batch.pixel_bounds) {
        instance_stream_.resize(batch.stream_begin + components * count);
        float* out = instance_stream_.data() + batch.stream_begin;
        for (std::size_t i = 0; i < count; ++i) {
            const auto bounds = instance_pixel_bounds(t, xy[2 * i], xy[2 * i + 1],
                                                      left, top, width, height);
            out = std::copy(bounds.begin(), bounds.end(), out);
        }
    } else {
        batch.rect = {static_cast<float>(left), static_cast<float>(top),
                      static_cast<float>(right), static_cast<float>(bottom)};
        batch.world_to_pixel = {static_cast<float>(t.m00), 0, 0, 0, static_cast<float>(t.m11), 0,
                                static_cast<float>(t.m02), static_cast<float>(t.m12), 1};
        instance_stream_.insert(instance_stream_.end(), xy, xy + 2 * count);
    }
    draw_item item;
    item.stage = collect_stage_;
    item.topology = geometry_kind::instances;
    item.layer = layer;
    item.z = z;
    item.tex = tex;
    item.blend = state_.blend_set ? state_.blend : blend_state::normal;
    item.vertex_begin = instance_batches_.size();
    instance_batches_.push_back(batch);
    draw_items_.push_back(item);
    stat_primitives_ += count;
#else
    (void)layer;
#endif
}

#if defined(WAG_HAVE_SDL3)
void renderer::init_instance_resources_() {
    constexpr char vs_source[] = R"(#version 330 core
layout(location = 0) in vec2 a_corner;
layout(location = 1) in vec2 a_xy;
uniform vec4 u_rect;
uniform vec2 u_uv_end;
uniform mat3 u_world_to_pixel;
uniform mat3 u_pixel_to_ndc;
out vec2 v_uv;
void main() {
    vec2 offset = vec2(a_corner.x == 0.0 ? u_rect.x : u_rect.z,
                       a_corner.y == 0.0 ? u_rect.y : u_rect.w);
    vec2 world = a_xy + offset;
    vec3 pixel = u_world_to_pixel * vec3(world, 1.0);
    gl_Position = vec4((u_pixel_to_ndc * pixel).xy, 0.0, 1.0);
    v_uv = a_corner * u_uv_end;
}
)";
    constexpr char bounds_vs_source[] = R"(#version 330 core
layout(location = 0) in vec2 a_corner;
layout(location = 1) in vec4 a_bounds;
uniform mat3 u_pixel_to_ndc;
uniform vec2 u_uv_end;
out vec2 v_uv;
void main() {
    vec2 pixel = vec2(a_corner.x == 0.0 ? a_bounds.x : a_bounds.z,
                      a_corner.y == 0.0 ? a_bounds.y : a_bounds.w);
    gl_Position = vec4((u_pixel_to_ndc * vec3(pixel, 1.0)).xy, 0.0, 1.0);
    v_uv = a_corner * u_uv_end;
}
)";
    constexpr char fs_source[] = R"(#version 330 core
in vec2 v_uv;
uniform sampler2D u_texture;
uniform bool u_mask;
out vec4 frag;
void main() {
    frag = u_mask ? vec4(1.0, 0.0, 0.0, 1.0) : texture(u_texture, v_uv);
}
)";
    const auto fs = light_compile_stage(gl_api::fragment_shader, fs_source, "位置实例片元");
    const auto link_pipeline = [fs](const char* source, const char* label) {
        const auto vs = light_compile_stage(gl_api::vertex_shader, source, label);
        instance_pipeline pipeline;
        pipeline.program = light_link_stage(vs, fs);
        gl_api::delete_shader(vs);
        pipeline.uv_end = gl_api::get_uniform_location(pipeline.program, "u_uv_end");
        pipeline.ndc = gl_api::get_uniform_location(pipeline.program, "u_pixel_to_ndc");
        pipeline.mask = gl_api::get_uniform_location(pipeline.program, "u_mask");
        return pipeline;
    };
    xy_pipeline_ = link_pipeline(vs_source, "位置实例顶点");
    bounds_pipeline_ = link_pipeline(bounds_vs_source, "像素边界实例顶点");
    gl_api::delete_shader(fs);
    instance_u_rect_ = gl_api::get_uniform_location(xy_pipeline_.program, "u_rect");
    instance_u_world_ = gl_api::get_uniform_location(xy_pipeline_.program, "u_world_to_pixel");

    constexpr float corners[] = {0, 0, 1, 0, 1, 1, 0, 1};
    gl_api::gen_vertex_arrays(1, &instance_vao_);
    gl_api::gen_buffers(1, &unit_quad_vbo_);
    gl_api::gen_buffers(1, &instance_xy_vbo_);
    gl_api::bind_vertex_array(instance_vao_);
    gl_api::bind_buffer(gl_api::array_buffer, unit_quad_vbo_);
    gl_api::buffer_data(gl_api::array_buffer, sizeof(corners), corners, GL_STATIC_DRAW);
    gl_api::vertex_attrib_pointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    gl_api::enable_vertex_attrib_array(0);
    gl_api::bind_buffer(gl_api::array_buffer, instance_xy_vbo_);
    gl_api::vertex_attrib_pointer(1, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    gl_api::enable_vertex_attrib_array(1);
    gl_api::vertex_attrib_divisor(1, 1);
    gl_api::bind_vertex_array(0);
    const auto err = gl_api::get_error();
    if (err != gl_api::no_error) {
        fail_internal("位置实例 VAO/VBO 初始化失败，GL error=" + std::to_string(err));
    }
}

void renderer::upload_instance_positions_() {
    if (instance_stream_.empty()) return;
    const auto bytes = static_cast<gl_api::sizeiptr_t>(instance_stream_.size() * sizeof(float));
    gl_api::bind_buffer(gl_api::array_buffer, instance_xy_vbo_);
    if (bytes > instance_buffer_bytes_) {
        gl_api::buffer_data(gl_api::array_buffer, bytes, instance_stream_.data(), gl_api::stream_draw);
        const auto err = gl_api::get_error();
        if (err != gl_api::no_error) {
            fail_internal("位置实例缓冲分配失败，bytes=" + std::to_string(bytes) +
                          " GL error=" + std::to_string(err));
        }
        instance_buffer_bytes_ = bytes;
    } else {
        gl_api::buffer_sub_data(gl_api::array_buffer, 0, bytes, instance_stream_.data());
    }
}

void renderer::emit_instance_geometry_(const instance_batch& batch, gl_api::uint_t texture,
                                       bool mask) {
    const auto& pipeline = batch.pixel_bounds ? bounds_pipeline_ : xy_pipeline_;
    gl_api::use_program(pipeline.program);
    gl_api::active_texture(GL_TEXTURE0);
    gl_api::bind_texture(GL_TEXTURE_2D, texture);
    gl_api::uniform_1i(pipeline.mask, mask);
    gl_api::uniform_2f(pipeline.uv_end, batch.uv_end[0], batch.uv_end[1]);
    if (!batch.pixel_bounds) {
        gl_api::uniform_4f(instance_u_rect_, batch.rect[0], batch.rect[1],
                           batch.rect[2], batch.rect[3]);
        gl_api::uniform_matrix_3fv(instance_u_world_, 1, GL_FALSE, batch.world_to_pixel.data());
    }
    gl_api::uniform_matrix_3fv(pipeline.ndc, 1, GL_FALSE, pixel_to_ndc_);
    gl_api::bind_vertex_array(instance_vao_);
    gl_api::bind_buffer(gl_api::array_buffer, instance_xy_vbo_);
    // GL 3.3 没有 baseInstance；只移动此 VAO 的位置流起点。
    gl_api::vertex_attrib_pointer(1, batch.pixel_bounds ? 4 : 2, GL_FLOAT, GL_FALSE, 0,
        reinterpret_cast<const void*>(batch.stream_begin * sizeof(float)));
    gl_api::draw_arrays_instanced(GL_TRIANGLE_FAN, 0, 4, batch.count);
}
#endif

} // namespace wag::draw
