/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file view3d_gl.cpp Draws the main map in 3D with OpenGL ES 3.0. */

#include "../first_game.h"
#include "../stdafx.h"

#define GL_GLEXT_PROTOTYPES
#if defined(_WIN32)
#	include <windows.h>
#endif
#if defined(__ANDROID__)
#	include "opengl_es.h"
#else
#	if defined(__APPLE__)
#		define GL_SILENCE_DEPRECATION
#		include <OpenGL/gl3.h>
#	else
#		include <GL/gl.h>
#	endif
#	include "../3rdparty/opengl/glext.h"
#endif

#include "view3d_gl.h"
#include "../view3d.h"
#include "../blitter/factory.hpp"
#include "../company_base.h"
#include "../company_func.h"
#include "../core/backup_type.hpp"
#include "../debug.h"
#include "../gfx_func.h"
#include "../landscape.h"
#include "../map_func.h"
#include "../openttd.h"
#include "../progress.h"
#include "../settings_type.h"
#include "../signs_base.h"
#include "../station_base.h"
#include "../strings_func.h"
#include "../touch_func.h"
#include "../town.h"
#include "../train.h"
#include "../transparency.h"
#include "../trouble.h"
#include "../trouble_gui.h"
#include "../viewport_func.h"
#include "../waypoint_base.h"
#include "../window_func.h"
#include "../window_gui.h"
#include "../zoom_func.h"

#include "table/strings.h"

#include "../safeguards.h"

/** All functions of OpenGL that are used here. */
#define GL_FUNCTIONS(GL) \
	GL(glActiveTexture) GL(glAttachShader) GL(glBindAttribLocation) GL(glBindBuffer) GL(glBindFramebuffer) GL(glBindTexture) \
	GL(glBindVertexArray) GL(glBlendFunc) GL(glBufferData) GL(glCheckFramebufferStatus) GL(glClear) GL(glClearColor) GL(glColorMask) \
	GL(glCompileShader) GL(glCreateProgram) GL(glCreateShader) GL(glDeleteBuffers) GL(glDeleteFramebuffers) GL(glDeleteProgram) \
	GL(glDeleteShader) GL(glDeleteTextures) GL(glDeleteVertexArrays) GL(glDepthFunc) GL(glDepthMask) GL(glDisable) GL(glDrawArrays) \
	GL(glDrawBuffers) GL(glDrawElements) GL(glEnable) GL(glEnableVertexAttribArray) GL(glFramebufferTexture2D) GL(glGenBuffers) \
	GL(glGenFramebuffers) GL(glGenTextures) GL(glGenVertexArrays) GL(glGetError) GL(glGetIntegerv) GL(glGetProgramInfoLog) \
	GL(glGetProgramiv) GL(glGetShaderInfoLog) GL(glGetShaderiv) GL(glGetUniformLocation) GL(glLinkProgram) GL(glPixelStorei) \
	GL(glPolygonOffset) GL(glReadBuffer) GL(glShaderSource) GL(glTexImage2D) GL(glTexParameteri) GL(glUniform1f) GL(glUniform1i) \
	GL(glUniform2f) GL(glUniform3f) GL(glUniform4f) GL(glUniformMatrix4fv) GL(glUseProgram) GL(glVertexAttribIPointer) \
	GL(glVertexAttribPointer) GL(glViewport)

#define GL(function) static decltype(&function) _ ## function;
GL_FUNCTIONS(GL)
#undef GL

/* ---- Shaders ---- */

#ifdef __APPLE__
#define VIEW3D_VERSION "#version 150\n"
#else
#define VIEW3D_VERSION "#version 300 es\n"
#endif

static const char * const VERTEX_COMMON = VIEW3D_VERSION R"(
#ifdef GL_ES
precision highp float;
precision highp int;
#endif
in vec4 a_pos;
in vec3 a_normal;
in uint a_material;
in vec4 a_colour;
uniform mat4 u_matrix;
uniform vec3 u_offset;
uniform float u_fade;
/* Position relative to the origin; plants and buildings sink into the ground when highlighting the tracks. */
vec3 position()
{
	vec3 p = a_pos.xyz / 128.0;
	if (a_material == 4u || a_material == 5u) p.z = mix(p.z, a_pos.w / 128.0, u_fade * 0.93);
	return p + u_offset;
}
)";

static const char * const SCENE_VERTEX = R"(
uniform mat4 u_shadow_matrix;
uniform vec3 u_eye;
uniform vec3 u_sun;
uniform float u_shadow_texel;
out vec3 v_pos;
out vec3 v_shadow;
out vec3 v_colour;
out float v_height;
out vec3 v_normal;
flat out uint v_material;
void main()
{
	vec3 p = position();
	v_pos = p;
	v_normal = a_normal;
	v_material = a_material;
	v_height = (a_pos.z - a_pos.w) / 128.0;
	v_colour = a_colour.rgb * a_colour.rgb;
	/* Look up the shadow slightly in front of the surface, more so if the sun is at a low angle to it. */
	vec3 n = normalize(a_normal);
	vec3 q = p + n * u_shadow_texel * (1.0 + 2.0 * (1.0 - abs(dot(n, u_sun)))) ;
	v_shadow = (u_shadow_matrix * vec4(q, 1.0)).xyz * 0.5 + 0.5;
	gl_Position = u_matrix * vec4(p, 1.0);
}
)";

static const char * const SCENE_FRAGMENT = VIEW3D_VERSION R"(
#ifdef GL_ES
precision highp float;
precision highp int;
precision highp sampler2DShadow;
#endif
uniform sampler2DShadow u_shadow;
uniform vec3 u_eye;
uniform vec3 u_sun;
uniform vec3 u_origin;
uniform vec3 u_sky;
uniform vec2 u_fog;
uniform float u_shadow_size;
uniform float u_time;
uniform float u_fade;
in vec3 v_pos;
in vec3 v_shadow;
in vec3 v_colour;
in float v_height;
in vec3 v_normal;
flat in uint v_material;
out vec4 colour;

float sunlight()
{
	vec2 edge = abs(v_shadow.xy - 0.5) * 2.0;
	float outside = smoothstep(0.86, 0.98, max(edge.x, edge.y));
	if (outside >= 1.0) return 1.0;
	float t = 0.75 / u_shadow_size;
	float s = texture(u_shadow, v_shadow + vec3(-t, -t, 0.0)) + texture(u_shadow, v_shadow + vec3(t, -t, 0.0))
		+ texture(u_shadow, v_shadow + vec3(-t, t, 0.0)) + texture(u_shadow, v_shadow + vec3(t, t, 0.0));
	return mix(s * 0.25, 1.0, outside);
}

float noise(vec2 p)
{
	vec2 i = floor(p), f = fract(p);
	f = f * f * (3.0 - 2.0 * f);
	vec4 h = fract(sin(mod(vec4(i.x, i.x + 1.0, i.x, i.x + 1.0) * 12.9898 + vec4(i.y, i.y, i.y + 1.0, i.y + 1.0) * 78.233, 6.2831853)) * 4375.85);
	return mix(mix(h.x, h.y, f.x), mix(h.z, h.w, f.x), f.y);
}

void main()
{
	vec3 to_eye = u_eye - v_pos;
	float dist = length(to_eye);
	vec3 c = v_colour;
	vec3 lit;
	if (v_material == 3u) {
		lit = c * 1.25;
	} else if (v_material == 1u) {
		vec2 w = v_pos.xy + u_origin.xy;
		float calm = clamp(24.0 / dist, 0.15, 1.0);
		vec2 slope = vec2(cos(w.x * 5.1 + w.y * 2.3 + u_time * 1.3) + cos(w.x * -3.7 + w.y * 7.9 + u_time * 1.7),
				cos(w.y * 4.7 - w.x * 1.9 + u_time * 1.1) + cos(w.y * 9.1 + w.x * 4.3 - u_time * 1.9)) * 0.045 * calm;
		vec3 n = normalize(vec3(slope, 1.0));
		vec3 e = to_eye / dist;
		float fresnel = 0.06 + 0.7 * pow(1.0 - max(dot(n, e), 0.0), 4.0);
		float s = sunlight();
		lit = c * (0.55 + 0.45 * s) * (0.94 + 0.12 * noise(w * 0.7 + u_time * 0.05));
		lit = mix(lit, u_sky * u_sky, fresnel);
		lit += vec3(1.0, 0.95, 0.8) * pow(max(dot(n, normalize(e + u_sun)), 0.0), 180.0) * 0.8 * s;
	} else {
		vec3 n = normalize(v_normal);
		float d = max(dot(n, u_sun), 0.0);
		if (d > 0.0) d *= sunlight();
		float up = n.z * 0.5 + 0.5;
		vec3 light = mix(vec3(0.20, 0.185, 0.17), vec3(0.36, 0.41, 0.50), up) + vec3(0.98, 0.90, 0.74) * d;
		if (v_material == 0u && n.z > 0.5) {
			vec2 w = v_pos.xy + u_origin.xy;
			c *= 0.92 + 0.10 * noise(w * 1.3) + 0.06 * noise(w * 7.0) * clamp(30.0 / dist, 0.0, 1.0);
		} else if (v_material == 4u || v_material == 5u) {
			c *= mix(0.72, 1.0, clamp(v_height * 2.6, 0.0, 1.0));
		}
		lit = c * light;
	}
	if (v_material != 2u && v_material != 6u && v_material != 3u) {
		/* Only the tracks matter: turn the rest into something like a printed map. */
		float l = dot(lit, vec3(0.3, 0.55, 0.15));
		vec3 paper = v_material == 1u ? vec3(0.60, 0.72, 0.78) : vec3(0.80, 0.79, 0.74) * (0.80 + 0.45 * l);
		lit = mix(lit, paper, u_fade * 0.88);
	}
	lit = mix(lit, u_sky * u_sky, smoothstep(u_fog.x, u_fog.y, dist));
	colour = vec4(sqrt(clamp(lit, 0.0, 1.0)), 1.0);
}
)";

static const char * const SHADOW_VERTEX = R"(
void main()
{
	gl_Position = u_matrix * vec4(position(), 1.0);
	/* Water is flat and vehicles have their own shadows. */
	if (a_material == 1u) gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
}
)";

static const char * const SHADOW_FRAGMENT = VIEW3D_VERSION R"(
#ifdef GL_ES
precision mediump float;
#endif
void main() {}
)";

/** Colours that are laid over the map, and the shadows of vehicles. */
static const char * const FLAT_VERTEX = R"(
uniform vec3 u_sun;
uniform float u_drop;
out vec4 v_colour;
void main()
{
	vec3 p = position();
	v_colour = a_colour;
	if (u_drop > 0.0) {
		float ground = a_pos.w / 128.0 + u_offset.z + 0.03;
		p.xy -= u_sun.xy / u_sun.z * max(0.0, p.z - ground);
		p.z = ground;
		v_colour = vec4(0.05, 0.08, 0.12, u_drop);
	}
	gl_Position = u_matrix * vec4(p, 1.0);
}
)";

static const char * const FLAT_FRAGMENT = VIEW3D_VERSION R"(
#ifdef GL_ES
precision mediump float;
#endif
uniform float u_alpha;
in vec4 v_colour;
out vec4 colour;
void main() { colour = vec4(v_colour.rgb, v_colour.a * u_alpha); }
)";

static const char * const LABEL_VERTEX = VIEW3D_VERSION R"(
#ifdef GL_ES
precision highp float;
#endif
uniform vec4 u_rect;
uniform vec2 u_screen;
out vec2 v_uv;
void main()
{
	v_uv = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1));
	vec2 p = (u_rect.xy + v_uv * u_rect.zw) / u_screen * 2.0 - 1.0;
	gl_Position = vec4(p.x, -p.y, 0.0, 1.0);
}
)";

static const char * const LABEL_FRAGMENT = VIEW3D_VERSION R"(
#ifdef GL_ES
precision highp float;
#endif
uniform sampler2D u_texture;
uniform vec4 u_rect;
in vec2 v_uv;
out vec4 colour;
void main()
{
	/* Round corners. */
	vec2 half_size = u_rect.zw * 0.5;
	float r = min(half_size.y, half_size.x);
	vec2 q = abs(v_uv * u_rect.zw - half_size) - (half_size - r);
	float d = length(max(q, 0.0)) - r;
	colour = vec4(texture(u_texture, v_uv).rgb, 0.88 * clamp(0.5 - d, 0.0, 1.0));
}
)";

/* ---- State ---- */

static constexpr int SHADOW_SIZE = 2048; ///< Width and height of the shadow map.
static constexpr float LOD_DISTANCE = 46; ///< Pieces of the map closer to the camera than this have all details.
static constexpr Vec3 SKY{0.78f, 0.88f, 0.94f}; ///< Colour of the sky and of the haze.
static const Vec3 SUN = Vec3{0.62f, -0.30f, 0.74f}.Normalized(); ///< Direction to the sun.

using Clock = std::chrono::steady_clock;

/** Shader program with its parameters. */
struct Program3D {
	GLuint id = 0;
	GLint matrix, offset, fade, shadow_matrix, eye, sun, shadow_texel, shadow, origin, sky, fog, shadow_size, time, drop, alpha, rect, screen, texture;
};

/** Buffer with quads. */
struct Buffer3D {
	GLuint vao = 0, vbo = 0;
	uint quads = 0;
};

/** Piece of the map. */
struct Chunk3D {
	Buffer3D mesh, lines;
	bool detailed = false; ///< Whether it was built with all details.
	uint32_t seen = 0;     ///< Last frame in which it was visible.
	Clock::time_point built{};
};

/** Texture with a name. */
struct LabelTexture {
	GLuint texture = 0;
	int width = 0, height = 0;
	uint32_t seen = 0;
};

/** Everything on the GPU. */
struct Renderer3D {
	bool ready = false;
	Program3D scene, shadow, flat, label;
	GLuint shadow_texture = 0, shadow_framebuffer = 0;
	GLuint index_buffer = 0, empty_vao = 0;
	uint index_quads = 0;
	Buffer3D vehicles, occupied, selection, surroundings;

	std::vector<Chunk3D> chunks;
	std::vector<uint> visible;            ///< Pieces of the map to draw.
	std::map<std::string, LabelTexture> label_textures;

	/* What to draw, as of the last time the game was looked at. */
	bool drawing = false;
	Camera3D camera;                      ///< Camera relative to #origin.
	Vec3 origin;
	uint32_t frame = 0;
	Clock::time_point last_frame = Clock::now();
	Clock::time_point start = Clock::now();

	Vec3 shadow_centre;                   ///< Middle of the shadow map, in map coordinates.
	float shadow_radius = 0;
	bool shadow_dirty = true;
	float shadow_fade = 0;
};

static Renderer3D _r;

/* ---- Helpers ---- */

static GLuint CompileShader(GLenum type, std::initializer_list<const char *> source)
{
	GLuint shader = _glCreateShader(type);
	_glShaderSource(shader, static_cast<GLsizei>(source.size()), source.begin(), nullptr);
	_glCompileShader(shader);
	GLint ok = GL_FALSE;
	_glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	if (ok != GL_TRUE) {
		std::array<char, 1024> log{};
		_glGetShaderInfoLog(shader, static_cast<GLsizei>(log.size() - 1), nullptr, log.data());
		Debug(Facility::Driver, Severity::Critical, "3D view: shader: {}", log.data());
	}
	return shader;
}

static bool LinkProgram(Program3D &p, std::initializer_list<const char *> vertex, std::initializer_list<const char *> fragment)
{
	GLuint vs = CompileShader(GL_VERTEX_SHADER, vertex);
	GLuint fs = CompileShader(GL_FRAGMENT_SHADER, fragment);
	p.id = _glCreateProgram();
	_glAttachShader(p.id, vs);
	_glAttachShader(p.id, fs);
	/* GLSL 1.50 has no explicit vertex attribute locations. */
	_glBindAttribLocation(p.id, 0, "a_pos");
	_glBindAttribLocation(p.id, 1, "a_normal");
	_glBindAttribLocation(p.id, 2, "a_material");
	_glBindAttribLocation(p.id, 3, "a_colour");
	_glLinkProgram(p.id);
	_glDeleteShader(vs);
	_glDeleteShader(fs);
	GLint ok = GL_FALSE;
	_glGetProgramiv(p.id, GL_LINK_STATUS, &ok);
	if (ok != GL_TRUE) {
		std::array<char, 1024> log{};
		_glGetProgramInfoLog(p.id, static_cast<GLsizei>(log.size() - 1), nullptr, log.data());
		Debug(Facility::Driver, Severity::Critical, "3D view: program: {}", log.data());
		return false;
	}
	p.matrix = _glGetUniformLocation(p.id, "u_matrix");
	p.offset = _glGetUniformLocation(p.id, "u_offset");
	p.fade = _glGetUniformLocation(p.id, "u_fade");
	p.shadow_matrix = _glGetUniformLocation(p.id, "u_shadow_matrix");
	p.eye = _glGetUniformLocation(p.id, "u_eye");
	p.sun = _glGetUniformLocation(p.id, "u_sun");
	p.shadow_texel = _glGetUniformLocation(p.id, "u_shadow_texel");
	p.shadow = _glGetUniformLocation(p.id, "u_shadow");
	p.origin = _glGetUniformLocation(p.id, "u_origin");
	p.sky = _glGetUniformLocation(p.id, "u_sky");
	p.fog = _glGetUniformLocation(p.id, "u_fog");
	p.shadow_size = _glGetUniformLocation(p.id, "u_shadow_size");
	p.time = _glGetUniformLocation(p.id, "u_time");
	p.drop = _glGetUniformLocation(p.id, "u_drop");
	p.alpha = _glGetUniformLocation(p.id, "u_alpha");
	p.rect = _glGetUniformLocation(p.id, "u_rect");
	p.screen = _glGetUniformLocation(p.id, "u_screen");
	p.texture = _glGetUniformLocation(p.id, "u_texture");
	return true;
}

/** Make sure there are indices for this many quads. */
static void NeedIndices(uint quads)
{
	if (quads <= _r.index_quads) return;
	_r.index_quads = std::max(quads + quads / 2, 32768u);
	std::vector<uint32_t> indices;
	indices.reserve(static_cast<size_t>(_r.index_quads) * 6);
	for (uint32_t i = 0; i < _r.index_quads; i++) {
		for (uint32_t j : {0, 1, 2, 0, 2, 3}) indices.push_back(i * 4 + j);
	}
	_glBindVertexArray(_r.empty_vao);
	_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, _r.index_buffer);
	_glBufferData(GL_ELEMENT_ARRAY_BUFFER, indices.size() * sizeof(uint32_t), indices.data(), GL_STATIC_DRAW);
}

static void Upload(Buffer3D &buffer, const Mesh3D &mesh, GLenum usage)
{
	buffer.quads = static_cast<uint>(mesh.size() / 4);
	if (buffer.quads == 0) return;
	NeedIndices(buffer.quads);
	if (buffer.vao == 0) {
		_glGenVertexArrays(1, &buffer.vao);
		_glGenBuffers(1, &buffer.vbo);
		_glBindVertexArray(buffer.vao);
		_glBindBuffer(GL_ARRAY_BUFFER, buffer.vbo);
		_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, _r.index_buffer);
		for (GLuint i = 0; i < 4; i++) _glEnableVertexAttribArray(i);
		_glVertexAttribPointer(0, 4, GL_SHORT, GL_FALSE, sizeof(Vertex3D), reinterpret_cast<void *>(offsetof(Vertex3D, x)));
		_glVertexAttribPointer(1, 3, GL_BYTE, GL_TRUE, sizeof(Vertex3D), reinterpret_cast<void *>(offsetof(Vertex3D, nx)));
		_glVertexAttribIPointer(2, 1, GL_UNSIGNED_BYTE, sizeof(Vertex3D), reinterpret_cast<void *>(offsetof(Vertex3D, material)));
		_glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex3D), reinterpret_cast<void *>(offsetof(Vertex3D, colour)));
		_glBindVertexArray(0);
	}
	_glBindBuffer(GL_ARRAY_BUFFER, buffer.vbo);
	_glBufferData(GL_ARRAY_BUFFER, mesh.size() * sizeof(Vertex3D), mesh.data(), usage);
}

static void Free(Buffer3D &buffer)
{
	if (buffer.vao != 0) {
		_glDeleteVertexArrays(1, &buffer.vao);
		_glDeleteBuffers(1, &buffer.vbo);
	}
	buffer = {};
}

static void DrawBuffer(const Buffer3D &buffer)
{
	if (buffer.quads == 0) return;
	_glBindVertexArray(buffer.vao);
	_glDrawElements(GL_TRIANGLES, buffer.quads * 6, GL_UNSIGNED_INT, nullptr);
}

/** Whether the detailed look can be used. */
enum class DetailedState : uint8_t {
	Unused, ///< It was not tried yet.
	Ready, ///< It is loaded.
	Unusable, ///< The driver can't do it.
};

static DetailedState _detailed_state = DetailedState::Unused;
static GetOGLProcAddressProc _get_proc = nullptr; ///< Looks up the functions of OpenGL.

/**
 * Prepare for drawing the map in 3D in the current context.
 * @param get_proc Function to look up the functions of OpenGL.
 * @return Whether it is possible.
 */
bool View3DInit(GetOGLProcAddressProc get_proc)
{
	_get_proc = get_proc;
	_detailed_state = DetailedState::Unused;
	bool complete = true;
#define GL(function) _ ## function = reinterpret_cast<decltype(_ ## function)>(get_proc(#function)); complete &= _ ## function != nullptr;
	GL_FUNCTIONS(GL)
#undef GL
	if (!complete) return false;

	if (!LinkProgram(_r.scene, {VERTEX_COMMON, SCENE_VERTEX}, {SCENE_FRAGMENT})) return false;
	if (!LinkProgram(_r.shadow, {VERTEX_COMMON, SHADOW_VERTEX}, {SHADOW_FRAGMENT})) return false;
	if (!LinkProgram(_r.flat, {VERTEX_COMMON, FLAT_VERTEX}, {FLAT_FRAGMENT})) return false;
	if (!LinkProgram(_r.label, {LABEL_VERTEX}, {LABEL_FRAGMENT})) return false;

	_glGenBuffers(1, &_r.index_buffer);
	_glGenVertexArrays(1, &_r.empty_vao);

	_glActiveTexture(GL_TEXTURE0);
	_glGenTextures(1, &_r.shadow_texture);
	_glBindTexture(GL_TEXTURE_2D, _r.shadow_texture);
	_glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
	_glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, SHADOW_SIZE, SHADOW_SIZE, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
	_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
	_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
	_glBindTexture(GL_TEXTURE_2D, 0);

	GLint screen = 0;
	_glGetIntegerv(GL_FRAMEBUFFER_BINDING, &screen);
	_glGenFramebuffers(1, &_r.shadow_framebuffer);
	_glBindFramebuffer(GL_FRAMEBUFFER, _r.shadow_framebuffer);
	_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, _r.shadow_texture, 0);
	GLenum none = GL_NONE;
	_glDrawBuffers(1, &none);
	_glReadBuffer(GL_NONE);
	bool usable = _glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
	_glBindFramebuffer(GL_FRAMEBUFFER, screen);
	if (!usable) return false;

	GLint depth = 0, samples = 0;
#ifdef __APPLE__
	glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, screen == 0 ? GL_DEPTH : GL_DEPTH_ATTACHMENT,
			GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE, &depth);
#else
	_glGetIntegerv(GL_DEPTH_BITS, &depth);
#endif
	_glGetIntegerv(GL_SAMPLES, &samples);
	Debug(Facility::Driver, Severity::Error, "3D view: depth buffer with {} bits, {} samples", depth, samples);
	if (depth < 16) return false;

	_r.ready = true;
	_view3d.available = true;
	return true;
}

/** Forget everything on the GPU, because the context is destroyed. */
void View3DContextLost()
{
	_view3d.available = false;
	_view3d.detailed = false;
	Detailed3D::ContextLost();
	_r = Renderer3D{};
}

/* ---- Looking at the game ---- */

/** Whether a box, relative to the origin, may be visible. */
static bool IsBoxVisible(const Mat4 &m, const Vec3 &a, const Vec3 &b)
{
	std::array<int, 5> outside{};
	for (int i = 0; i < 8; i++) {
		float x = (i & 1) != 0 ? b.x : a.x, y = (i & 2) != 0 ? b.y : a.y, z = (i & 4) != 0 ? b.z : a.z;
		float cx = m[0] * x + m[4] * y + m[8] * z + m[12];
		float cy = m[1] * x + m[5] * y + m[9] * z + m[13];
		float cw = m[3] * x + m[7] * y + m[11] * z + m[15];
		if (cx < -cw) outside[0]++;
		if (cx > cw) outside[1]++;
		if (cy < -cw) outside[2]++;
		if (cy > cw) outside[3]++;
		if (cw < 0) outside[4]++;
	}
	return std::ranges::find(outside, 8) == outside.end();
}

/** Draw a name with the fonts of the game. */
static LabelTexture &GetLabelTexture(const Label3D &label)
{
	std::string key = fmt::format("{} {:02x}{:02x}{:02x}{}", GetCharacterHeight(FontSize::Normal), label.background.r, label.background.g, label.background.b, label.text);
	LabelTexture &t = _r.label_textures[key];
	t.seen = _r.frame;
	if (t.texture != 0) return t;

	Dimension d = GetStringBoundingBox(label.text);
	int pad_x = std::max<int>(6, TouchDp(8)), pad_y = std::max<int>(2, TouchDp(3));
	t.width = std::min<int>(d.width + 2 * pad_x, 1024);
	t.height = std::min<int>(d.height + 2 * pad_y, 256);
	std::vector<uint32_t> pixels(static_cast<size_t>(t.width) * t.height, Colour(label.background.r, label.background.g, label.background.b).data);
	{
		DrawPixelInfo dpi{.dst_ptr = pixels.data(), .left = 0, .top = 0, .width = t.width, .height = t.height, .pitch = t.width, .zoom = ZoomLevel::Min};
		AutoRestoreBackup screen_backup(_screen, dpi);
		AutoRestoreBackup disable_anim_backup(_screen_disable_anim, true);
		AutoRestoreBackup dpi_backup(_cur_dpi, &dpi);
		DrawString(pad_x, t.width - 1, pad_y, label.text, TextColour::White);
	}
	std::vector<uint8_t> rgba;
	rgba.reserve(pixels.size() * 4);
	for (uint32_t p : pixels) {
		Colour c(p);
		rgba.insert(rgba.end(), {c.r, c.g, c.b, 255});
	}
	_glGenTextures(1, &t.texture);
	_glActiveTexture(GL_TEXTURE0);
	_glBindTexture(GL_TEXTURE_2D, t.texture);
	_glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
	_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, t.width, t.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
	_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	_glBindTexture(GL_TEXTURE_2D, 0);
	return t;
}

/** Find the names that are in sight, and where to show them. */
static void CollectLabels()
{
	std::vector<Label3D> &labels = _view3d.labels;
	labels.clear();
	if (_game_mode == GameMode::Menu || BlitterFactory::GetCurrentBlitter()->GetScreenDepth() != 32) return;

	const Camera3D &c = _view3d.camera;
	float range = c.distance * 1.7f;
	bool competitors = _display_opt.Test(DisplayOption::ShowCompetitorSigns);
	bool signs = !IsInvisibilitySet(TransparencyOption::Signs);
	auto add = [&](Label3D::Type type, uint32_t id, float x, float y, float height, Colour3D background, auto &&text) {
		if (std::abs(x - c.target.x) > range || std::abs(y - c.target.y) > range) return;
		Label3D label{type, id, {}, background, {x, y, 0}};
		label.pos.z = GetSlopePixelZ(static_cast<int>(x * TILE_SIZE), static_cast<int>(y * TILE_SIZE)) / static_cast<float>(TILE_SIZE) + height;
		if (!c.Project(label.pos, label.x, label.y)) return;
		if (label.x < 0 || label.x > c.width || label.y < 0 || label.y > c.height) return;
		label.text = text();
		labels.push_back(std::move(label));
	};
	auto owner_colour = [](Owner owner) {
		Colour3D result{0x59656A};
		if (const Company *company = Company::GetIfValid(owner); company != nullptr) {
			const Colour &p = _cur_palette.palette[GetColourGradient(company->colour, Shade::Dark).p];
			result = Colour3D{static_cast<uint32_t>(p.r << 16 | p.g << 8 | p.b)};
		}
		return result;
	};

	if (signs) {
		for (const BaseStation *st : BaseStation::Iterate()) {
			bool is_station = Station::IsExpected(st);
			if (!_display_opt.Test(is_station ? DisplayOption::ShowStationNames : DisplayOption::ShowWaypointNames)) continue;
			if (!competitors && _local_company != st->owner && st->owner != OWNER_NONE) continue;
			/* When far away, only what can be told apart. */
			if (c.distance > 70 && !is_station) continue;
			TileArea ta = st->spread;
			if (ta.tile == INVALID_TILE || ta.w == 0) ta = TileArea(st->xy, 1, 1);
			add(is_station ? Label3D::Type::Station : Label3D::Type::Waypoint, st->index.base(), TileX(ta.tile) + ta.w / 2.0f, TileY(ta.tile) + ta.h / 2.0f, 1.0f, owner_colour(st->owner), [st] { return st->GetCachedName(); });
		}
	}
	if (_display_opt.Test(DisplayOption::ShowTownNames)) {
		for (const Town *t : Town::Iterate()) {
			if (IsFirstGamePinTown(t->index)) continue; // Is a hint below.
			add(Label3D::Type::Town, t->index.base(), TileX(t->xy) + 0.5f, TileY(t->xy) + 0.5f, 1.8f, {0x26343A}, [t] { return t->GetCachedName(); });
		}
	}
	if (signs && _display_opt.Test(DisplayOption::ShowSigns)) {
		for (const Sign *si : Sign::Iterate()) {
			if (!competitors && _local_company != si->owner && si->owner != OWNER_DEITY) continue;
			add(Label3D::Type::Sign, si->index.base(), static_cast<float>(si->x) / TILE_SIZE, static_cast<float>(si->y) / TILE_SIZE, 0.6f, owner_colour(si->owner), [si] { return GetString(STR_SIGN_NAME, si->index); });
		}
	}

	for (TileIndex tile : GetFirstGamePins()) {
		add(Label3D::Type::Hint, tile.base(), TileX(tile) + 0.5f, TileY(tile) + 0.5f, 1.5f * std::max(1.0f, c.distance / 24), {0xB85A00}, [tile] { return GetFirstGamePinName(tile); });
	}

	auto is_mark = [](const Label3D &l) { return l.type == Label3D::Type::Hint || l.type == Label3D::Type::TrainTrouble || l.type == Label3D::Type::StationTrouble; };
	for (const Trouble &t : GetTroubleMarks()) {
		static constexpr Colour3D RED{0xD5342B};
		auto text = [] { return GetString(STR_TROUBLE_MARK); };
		if (const Train *v = Train::GetIfValid(t.cause); v != nullptr) {
			Vec3 pos = GetVehiclePosition3D(v->GetMovingFront());
			add(Label3D::Type::TrainTrouble, v->index.base(), pos.x, pos.y, 1.3f, RED, text);
		} else if (const Station *st = Station::GetIfValid(t.station); st != nullptr) {
			add(Label3D::Type::StationTrouble, st->index.base(), TileX(st->xy) + 0.5f, TileY(st->xy) + 0.5f, 1.8f, RED, text);
		}
	}

	/* The nearest ones win when there is not enough room for all; marks always do. */
	std::ranges::stable_sort(labels, {}, [&](const Label3D &l) { Vec3 d = l.pos - c.target; return is_mark(l) ? -1.0f : d.Dot(d) * (l.type == Label3D::Type::Town ? 0.6f : 1.0f); });
	uint shown = 0;
	for (size_t i = 0; i < labels.size() && shown < 40; i++) {
		Label3D &label = labels[i];
		if (label.text.empty()) continue;
		const LabelTexture &t = GetLabelTexture(label);
		bool free = std::none_of(labels.begin(), labels.begin() + i, [&](const Label3D &o) {
			return o.width > 0 && std::abs(o.x - label.x) < (o.width + t.width) / 2 + 4 && std::abs(o.y - label.y) < (o.height + t.height) / 2 + 4;
		});
		if (!free) continue;
		label.width = static_cast<float>(t.width);
		label.height = static_cast<float>(t.height);
		shown++;
	}
	std::erase_if(labels, [](const Label3D &l) { return l.width == 0; });

	if (_r.frame % 128 == 0) {
		std::erase_if(_r.label_textures, [](auto &i) {
			if (i.second.seen + 256 >= _r.frame) return false;
			_glDeleteTextures(1, &i.second.texture);
			return true;
		});
	}
}

/** Build the pieces of the map that are needed; as many as there is time for. */
static void UpdateChunks(const Mat4 &matrix)
{
	auto now = Clock::now();
	const Camera3D &c = _r.camera;
	Vec3 eye = c.Eye();

	struct Job { uint index; float order; bool detailed; };
	static std::vector<Job> jobs;
	jobs.clear();
	_r.visible.clear();

	float reach = c.distance * 3.2f + CHUNK3D_SIZE;
	int cx0 = std::max(0, static_cast<int>((_r.origin.x - reach) / CHUNK3D_SIZE)), cx1 = std::min<int>(_view3d.chunks_x - 1, static_cast<int>((_r.origin.x + reach) / CHUNK3D_SIZE));
	int cy0 = std::max(0, static_cast<int>((_r.origin.y - reach) / CHUNK3D_SIZE)), cy1 = std::min<int>(_view3d.chunks_y - 1, static_cast<int>((_r.origin.y + reach) / CHUNK3D_SIZE));
	bool missing = false;
	for (int cy = cy0; cy <= cy1; cy++) {
		for (int cx = cx0; cx <= cx1; cx++) {
			Vec3 a = Vec3{static_cast<float>(cx * CHUNK3D_SIZE), static_cast<float>(cy * CHUNK3D_SIZE), 0} - _r.origin;
			Vec3 b = a + Vec3{CHUNK3D_SIZE, CHUNK3D_SIZE, 0};
			/* The land in sight is around the height of the middle; allow for hills and high buildings. */
			a.z = -_r.origin.z;
			b.z = std::max(4.0f, 10.0f - _r.origin.z);
			b.z = std::max(b.z, _settings_game.construction.map_height_limit * 0.5f + 3 - _r.origin.z);
			if (!IsBoxVisible(matrix, a, b)) continue;

			uint index = cy * _view3d.chunks_x + cx;
			Chunk3D &chunk = _r.chunks[index];
			chunk.seen = _r.frame;
			_r.visible.push_back(index);

			Vec3 nearest{Clamp(eye.x, a.x, b.x), Clamp(eye.y, a.y, b.y), 0};
			Vec3 d = nearest - eye;
			float distance = std::sqrt(d.Dot(d));
			bool built = chunk.built != Clock::time_point{};
			/* Do not switch back and forth at the border. */
			bool detailed = distance < LOD_DISTANCE + (built && chunk.detailed ? 5.0f : 0.0f);
			if (!built) {
				missing = true;
				jobs.push_back({index, distance, detailed});
			} else if (_view3d.dirty[index] != 0 && now - chunk.built > std::chrono::milliseconds(250)) {
				jobs.push_back({index, distance + 200, detailed});
			} else if (chunk.detailed != detailed) {
				jobs.push_back({index, distance + 400, detailed});
			}
		}
	}

	std::ranges::sort(jobs, {}, &Job::order);
	auto deadline = now + std::chrono::milliseconds(missing ? 12 : 5);
	static Mesh3D mesh, lines;
	for (const Job &job : jobs) {
		Chunk3D &chunk = _r.chunks[job.index];
		_view3d.dirty[job.index] = 0;
		chunk.detailed = job.detailed;
		BuildChunk3D(job.index % _view3d.chunks_x, job.index / _view3d.chunks_x, job.detailed, mesh, lines);
		Upload(chunk.mesh, mesh, GL_STATIC_DRAW);
		Upload(chunk.lines, lines, GL_STATIC_DRAW);
		chunk.built = Clock::now();
		_r.shadow_dirty = true;
		if (chunk.built > deadline) break;
	}

	if (_r.frame % 64 == 0) {
		size_t quads = 0;
		for (const Chunk3D &chunk : _r.chunks) quads += chunk.mesh.quads;
		if (quads * 4 * sizeof(Vertex3D) > 128 * 1024 * 1024) {
			for (Chunk3D &chunk : _r.chunks) {
				if (chunk.seen + 120 > _r.frame || chunk.mesh.vao == 0) continue;
				Free(chunk.mesh);
				Free(chunk.lines);
				chunk = {};
			}
		}
	}
}

/** Free everything about the map. */
static void FreeMap()
{
	for (Chunk3D &chunk : _r.chunks) {
		Free(chunk.mesh);
		Free(chunk.lines);
	}
	_r.chunks.clear();
	_r.visible.clear();
	_r.vehicles.quads = _r.occupied.quads = _r.selection.quads = 0;
	_view3d.labels.clear();
	ResetMeshes3D();
}

/** Change to the look that was chosen in the settings. The detailed one is only loaded when it is used. */
static void ChooseLook()
{
	bool wanted = _settings_client.gui.map_3d_look != 0 && _detailed_state != DetailedState::Unusable;
	if (wanted == _view3d.detailed) return;
	if (wanted && _detailed_state == DetailedState::Unused) {
		GLint unpack_row = 0;
		_glGetIntegerv(GL_UNPACK_ROW_LENGTH, &unpack_row);
		_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
		bool usable = Detailed3D::Init(_get_proc);
		_glPixelStorei(GL_UNPACK_ROW_LENGTH, unpack_row);
		_detailed_state = usable ? DetailedState::Ready : DetailedState::Unusable;
		if (!usable) {
			Debug(Facility::Driver, Severity::Error, "3D view: the detailed look can't be used with this OpenGL driver");
			return;
		}
	}
	if (wanted) {
		FreeMap();
		_r.drawing = false;
	} else {
		Detailed3D::Leave();
	}
	_view3d.detailed = wanted;
	Camera3D &c = _view3d.camera;
	c.min_distance = wanted ? Camera3D::MIN_DISTANCE_DETAILED : Camera3D::MIN_DISTANCE;
	c.distance = std::max(c.distance, c.min_distance);
}

/** Get everything from the game that is needed for drawing. The game must be waiting. */
void View3DPrepare()
{
	if (!_r.ready) return;
	ChooseLook();
	if (_view3d.detailed) {
		Detailed3D::Prepare();
		return;
	}
	bool was_drawing = std::exchange(_r.drawing, IsMainView3D());
	if (!_r.drawing) return;
	if (HasModalProgress() || _switch_mode != SwitchMode::None) {
		/* The map is changing. Keep what there is, unless it is about another map. */
		if (_view3d.reset) _r.drawing = false;
		return;
	}
	GLint unpack_row = 0;
	_glGetIntegerv(GL_UNPACK_ROW_LENGTH, &unpack_row);
	_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);

	uint chunks_x = CeilDiv(Map::SizeX(), CHUNK3D_SIZE), chunks_y = CeilDiv(Map::SizeY(), CHUNK3D_SIZE);
	if (_view3d.reset.exchange(false) || chunks_x != _view3d.chunks_x || chunks_y != _view3d.chunks_y || _r.chunks.empty()) {
		FreeMap();
		_view3d.chunks_x = chunks_x;
		_view3d.chunks_y = chunks_y;
		_r.chunks.resize(static_cast<size_t>(chunks_x) * chunks_y);
		_view3d.dirty.assign(_r.chunks.size(), 1);
	}
	if (_view3d.all_dirty.exchange(false) || !was_drawing) std::ranges::fill(_view3d.dirty, 1);

	auto now = Clock::now();
	float dt = std::min(0.1f, std::chrono::duration<float>(now - _r.last_frame).count());
	_r.last_frame = now;
	_r.frame++;

	const Camera3D &c = _view3d.camera;
	_r.origin = {std::floor(c.target.x), std::floor(c.target.y), std::floor(c.target.z * 2) / 2};
	_r.camera = c;
	_r.camera.target = c.target - _r.origin;
	Mat4 matrix = _r.camera.ViewProjection();

	UpdateChunks(matrix);

	static Mesh3D mesh, occupied;
	float radius = std::min(c.distance * 2.2f + 8, 200.0f);
	BuildVehicles3D(_r.origin, radius, dt, mesh, occupied);
	Upload(_r.vehicles, mesh, GL_STREAM_DRAW);
	Upload(_r.occupied, occupied, GL_STREAM_DRAW);
	BuildSelection3D(_r.origin, static_cast<int>(std::min(radius, 100.0f)), mesh);
	Upload(_r.selection, mesh, GL_STREAM_DRAW);
	BuildSurroundings3D(_r.origin, mesh);
	Upload(_r.surroundings, mesh, GL_STREAM_DRAW);
	CollectLabels();

	_glPixelStorei(GL_UNPACK_ROW_LENGTH, unpack_row);
}

/* ---- Drawing ---- */

/** Projection from the sun. */
static Mat4 ShadowMatrix()
{
	Vec3 f = SUN * -1;
	Vec3 r = f.Cross({0, 0, 1}).Normalized();
	Vec3 u = r.Cross(f);
	Vec3 c = _r.shadow_centre - _r.origin;
	float s = 1 / _r.shadow_radius, d = 1 / (_r.shadow_radius + 30);
	return {s * r.x, s * u.x, d * f.x, 0, s * r.y, s * u.y, d * f.y, 0, s * r.z, s * u.z, d * f.z, 0, -s * r.Dot(c), -s * u.Dot(c), -d * f.Dot(c), 1};
}

static Vec3 ChunkOffset(uint index)
{
	return Vec3{static_cast<float>(index % _view3d.chunks_x * CHUNK3D_SIZE), static_cast<float>(index / _view3d.chunks_x * CHUNK3D_SIZE), 0} - _r.origin;
}

/** Update the shadow map, if what it shows moved or changed. */
static void DrawShadows()
{
	const Camera3D &c = _r.camera;
	float wanted = Clamp(c.distance * 0.95f, 12.0f, 85.0f);
	Vec3 centre = c.target + _r.origin;
	/* More of what is visible is behind the middle of the screen than in front of it. */
	centre = centre - Vec3{std::cos(c.yaw), std::sin(c.yaw), 0} * (c.distance * 0.18f);
	Vec3 d = centre - _r.shadow_centre;
	bool moved = std::sqrt(d.Dot(d)) > _r.shadow_radius * 0.12f || std::abs(wanted - _r.shadow_radius) > _r.shadow_radius * 0.15f;
	if (!moved && !_r.shadow_dirty && _r.shadow_fade == _view3d.fade) return;
	if (moved) {
		_r.shadow_radius = wanted;
		_r.shadow_centre = centre;
	}
	_r.shadow_dirty = false;
	_r.shadow_fade = _view3d.fade;

	GLint screen = 0;
	_glGetIntegerv(GL_FRAMEBUFFER_BINDING, &screen);
	_glBindFramebuffer(GL_FRAMEBUFFER, _r.shadow_framebuffer);
	_glViewport(0, 0, SHADOW_SIZE, SHADOW_SIZE);
	_glClear(GL_DEPTH_BUFFER_BIT);
	_glEnable(GL_POLYGON_OFFSET_FILL);
	_glPolygonOffset(1.5f, 2.0f);
	_glUseProgram(_r.shadow.id);
	Mat4 m = ShadowMatrix();
	_glUniformMatrix4fv(_r.shadow.matrix, 1, GL_FALSE, m.data());
	_glUniform1f(_r.shadow.fade, _view3d.fade);
	for (uint i : _r.visible) {
		Vec3 o = ChunkOffset(i);
		_glUniform3f(_r.shadow.offset, o.x, o.y, o.z);
		DrawBuffer(_r.chunks[i].mesh);
	}
	_glDisable(GL_POLYGON_OFFSET_FILL);
	_glBindFramebuffer(GL_FRAMEBUFFER, screen);
	_glViewport(0, 0, _screen.width, _screen.height);
}

/**
 * Draw the map, as it was when the game was looked at last.
 * @return Whether there is something to draw.
 */
bool View3DPaint()
{
	if (_view3d.detailed) return Detailed3D::Paint();
	if (!_r.ready || !_r.drawing) return false;

	_glDisable(GL_BLEND);
	_glEnable(GL_DEPTH_TEST);
	_glDepthFunc(GL_LEQUAL);
	_glDepthMask(GL_TRUE);
	_glViewport(0, 0, _screen.width, _screen.height);
	_glClearColor(SKY.x, SKY.y, SKY.z, 1);
	_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	DrawShadows();

	const Camera3D &c = _r.camera;
	Mat4 matrix = c.ViewProjection();
	Mat4 shadow = ShadowMatrix();
	Vec3 eye = c.Eye();
	float fade = _view3d.fade;

	const Program3D &p = _r.scene;
	_glActiveTexture(GL_TEXTURE0);
	_glBindTexture(GL_TEXTURE_2D, _r.shadow_texture);
	_glUseProgram(p.id);
	_glUniform1i(p.shadow, 0);
	_glUniformMatrix4fv(p.matrix, 1, GL_FALSE, matrix.data());
	_glUniformMatrix4fv(p.shadow_matrix, 1, GL_FALSE, shadow.data());
	_glUniform3f(p.eye, eye.x, eye.y, eye.z);
	_glUniform3f(p.sun, SUN.x, SUN.y, SUN.z);
	_glUniform3f(p.origin, _r.origin.x, _r.origin.y, _r.origin.z);
	_glUniform3f(p.sky, SKY.x, SKY.y, SKY.z);
	_glUniform2f(p.fog, c.distance * 1.5f + 8, c.distance * 4.0f + 30);
	_glUniform1f(p.shadow_size, SHADOW_SIZE);
	_glUniform1f(p.shadow_texel, 2 * _r.shadow_radius / SHADOW_SIZE);
	_glUniform1f(p.time, std::fmod(std::chrono::duration<float>(_r.last_frame - _r.start).count(), 3600.0f));
	_glUniform1f(p.fade, fade);
	for (uint i : _r.visible) {
		Vec3 o = ChunkOffset(i);
		_glUniform3f(p.offset, o.x, o.y, o.z);
		DrawBuffer(_r.chunks[i].mesh);
	}

	_glUniform3f(p.offset, 0, 0, 0);
	DrawBuffer(_r.surroundings);

	/* What lies on the map. */
	const Program3D &f = _r.flat;
	_glEnable(GL_BLEND);
	_glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	_glUseProgram(f.id);
	_glUniformMatrix4fv(f.matrix, 1, GL_FALSE, matrix.data());
	_glUniform3f(f.sun, SUN.x, SUN.y, SUN.z);
	_glUniform1f(f.fade, fade);
	_glUniform1f(f.drop, 0);
	_glDepthMask(GL_FALSE);
	if (fade > 0) {
		/* Also show what is behind hills. */
		_glDisable(GL_DEPTH_TEST);
		_glUniform1f(f.alpha, fade);
		for (uint i : _r.visible) {
			Vec3 o = ChunkOffset(i);
			_glUniform3f(f.offset, o.x, o.y, o.z);
			DrawBuffer(_r.chunks[i].lines);
		}
		_glUniform3f(f.offset, 0, 0, 0);
		DrawBuffer(_r.occupied);
		_glEnable(GL_DEPTH_TEST);
	}
	_glUniform3f(f.offset, 0, 0, 0);
	_glUniform1f(f.alpha, 1);
	DrawBuffer(_r.selection);

	/* Shadows of vehicles; the depth test makes sure nothing is darkened twice. */
	_glDepthMask(GL_TRUE);
	_glDepthFunc(GL_LESS);
	_glUniform1f(f.drop, 0.32f * (1 - fade));
	DrawBuffer(_r.vehicles);
	_glDepthFunc(GL_LEQUAL);
	_glDisable(GL_BLEND);

	_glUseProgram(p.id);
	_glUniform3f(p.offset, 0, 0, 0);
	DrawBuffer(_r.vehicles);
	_glDisable(GL_DEPTH_TEST);

	/* Names. */
	_glEnable(GL_BLEND);
	_glUseProgram(_r.label.id);
	_glUniform1i(_r.label.texture, 0);
	_glUniform2f(_r.label.screen, static_cast<float>(c.width), static_cast<float>(c.height));
	_glBindVertexArray(_r.empty_vao);
	for (auto it = _view3d.labels.rbegin(); it != _view3d.labels.rend(); ++it) {
		const LabelTexture &t = GetLabelTexture(*it);
		_glBindTexture(GL_TEXTURE_2D, t.texture);
		_glUniform4f(_r.label.rect, std::round(it->x - it->width / 2), std::round(it->y - it->height / 2), it->width, it->height);
		_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	}

	_glBindVertexArray(0);
	_glBindTexture(GL_TEXTURE_2D, 0);
	_glClearColor(0, 0, 0, 1);
	return true;
}
