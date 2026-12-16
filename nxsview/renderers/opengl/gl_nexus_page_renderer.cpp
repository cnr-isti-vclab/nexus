#include "gl_nexus_page_renderer.h"

#include "../../globalgl.h"

#include <algorithm>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>

#include <QDebug>
#include <QVector4D>

namespace nx {
namespace {

constexpr auto vertex_shader = R"(
#version 430 core
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 color;
layout(location = 3) in vec2 texCoord;
uniform mat4 uMvp;
uniform mat4 uModelView;
uniform mat4 uTextureMatrix;
uniform vec4 uBaseColor;
uniform bool uUseVertexColors;
uniform bool uGenerateTexCoords;
out vec4 vertexColor;
out vec3 vertexNormal;
out vec2 vertexTexCoord;
void main() {
	gl_Position = uMvp * vec4(position, 1.0);
	vertexColor = uUseVertexColors ? color * uBaseColor : uBaseColor;
	vertexNormal = mat3(transpose(inverse(uModelView))) * normal;
	vertexTexCoord = uGenerateTexCoords
		? (uTextureMatrix * vec4(position, 1.0)).xy : texCoord;
}
)";

constexpr auto fragment_shader = R"(
#version 430 core
in vec4 vertexColor;
in vec3 vertexNormal;
in vec2 vertexTexCoord;
uniform sampler2DArray meshTexture;
uniform float uTextureLayer;
uniform vec3 uLightDirection;
uniform bool uUseTexture;
uniform bool uUseLighting;
out vec4 fragColor;
void main() {
	vec4 color = vertexColor;
	if(uUseTexture)
		color *= texture(meshTexture, vec3(vertexTexCoord, uTextureLayer));
	float light = 1.0;
	if(uUseLighting)
		light = 0.2 + 0.8 * max(dot(normalize(vertexNormal),
		                                  normalize(uLightDirection)), 0.0);
	fragColor = vec4(color.rgb * light, color.a);
}
)";

uint64_t checkedMultiply(uint64_t a, uint64_t b, const char *description) {
	if(b && a > std::numeric_limits<uint64_t>::max() / b)
		throw std::length_error(description);
	return a * b;
}

GLsizeiptr glBufferSize(uint64_t size) {
	if(size > static_cast<uint64_t>(std::numeric_limits<GLsizeiptr>::max()))
		throw std::length_error("OpenGL page buffer exceeds GLsizeiptr");
	return static_cast<GLsizeiptr>(size);
}

GLenum attributeType(const Attribute &attribute) {
	switch(attribute.type) {
	case Attribute::BYTE: return GL_BYTE;
	case Attribute::UNSIGNED_BYTE: return GL_UNSIGNED_BYTE;
	case Attribute::SHORT: return GL_SHORT;
	case Attribute::UNSIGNED_SHORT: return GL_UNSIGNED_SHORT;
	case Attribute::INT: return GL_INT;
	case Attribute::UNSIGNED_INT: return GL_UNSIGNED_INT;
	case Attribute::FLOAT: return GL_FLOAT;
	case Attribute::DOUBLE: return GL_DOUBLE;
	default: return 0;
	}
}

const void *bufferOffset(uint64_t offset) {
	if(offset > std::numeric_limits<std::uintptr_t>::max())
		throw std::length_error("OpenGL buffer offset exceeds uintptr_t");
	return reinterpret_cast<const void *>(static_cast<std::uintptr_t>(offset));
}

QVector4D colorVector(const Rgba8 &color) {
	return QVector4D(color.r / 255.0f, color.g / 255.0f,
	                 color.b / 255.0f, 1.0f);
}

std::vector<uint32_t> textureIds(const Nexus3D &model, uint32_t node) {
	std::vector<uint32_t> ids;
	const Node &mesh_node = model.nodes[node];
	for(uint32_t patch = mesh_node.first_patch;
	    patch < mesh_node.last_patch(); ++patch) {
		const uint32_t texture = model.patches[patch].texture;
		if(texture != 0xffffffff &&
		   std::find(ids.begin(), ids.end(), texture) == ids.end())
			ids.push_back(texture);
	}
	return ids;
}

void setAttribute(QOpenGLFunctions_4_3_Core *gl, GLuint index,
                  const Attribute &attribute, GLint minimum_components,
                  GLsizei stride, uint32_t offset, bool normalized) {
	if(!attribute.isNull() && attribute.number >= minimum_components) {
		gl->glEnableVertexAttribArray(index);
		gl->glVertexAttribPointer(index, std::min<GLint>(attribute.number, 4),
		                          attributeType(attribute), normalized, stride,
		                          bufferOffset(offset));
	} else {
		gl->glDisableVertexAttribArray(index);
	}
}

void checkGlError(QOpenGLFunctions_4_3_Core *gl, const char *operation) {
	const GLenum error = gl->glGetError();
	if(error != GL_NO_ERROR)
		throw std::runtime_error(std::string(operation) +
		                         " failed with OpenGL error " +
		                         std::to_string(error));
}

class ScopedVertexArray {
public:
	ScopedVertexArray(QOpenGLFunctions_4_3_Core *functions, GLuint vertex_array):
		gl(functions) {
		gl->glBindVertexArray(vertex_array);
	}
	~ScopedVertexArray() {
		gl->glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
		gl->glBindBuffer(GL_ARRAY_BUFFER, 0);
		gl->glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
		gl->glBindVertexArray(0);
	}

private:
	QOpenGLFunctions_4_3_Core *gl;
};

class ScopedProgramRelease {
public:
	explicit ScopedProgramRelease(QOpenGLShaderProgram &program): program(program) {}
	~ScopedProgramRelease() { program.release(); }

private:
	QOpenGLShaderProgram &program;
};

} // namespace

bool GLNexusPageRenderer::initialize() {
	if(initialized)
		return true;
	if(!program.addShaderFromSourceCode(QOpenGLShader::Vertex, vertex_shader) ||
	   !program.addShaderFromSourceCode(QOpenGLShader::Fragment, fragment_shader) ||
	   !program.link()) {
		qWarning() << "Failed to initialize Nexus page renderer:" << program.log();
		program.removeAllShaders();
		return false;
	}
	currentGLFunctions()->glGenVertexArrays(1, &vertex_array);
	if(!vertex_array) {
		qWarning() << "Failed to create Nexus page renderer vertex array";
		program.removeAllShaders();
		return false;
	}
	initialized = true;
	return true;
}

void GLNexusPageRenderer::releaseResources() {
	if(!initialized && pages.empty())
		return;
	auto *gl = currentGLFunctions();
	for(auto it = pages.begin(); it != pages.end();) {
		const PageKey key = it->first;
		++it;
		destroyPage(key);
	}
	if(vertex_array)
		gl->glDeleteVertexArrays(1, &vertex_array);
	vertex_array = 0;
	program.removeAllShaders();
	initialized = false;
}

void GLNexusPageRenderer::executeDeviceUpdates(NexusCache &cache) {
	for(const DeviceUpdate &update : cache.takeDeviceUpdates()) {
		DeviceUpdateResult result;
		result.id = update.id;
		try {
			execute(update);
			result.succeeded = true;
		} catch(const std::exception &error) {
			result.error = error.what();
		} catch(const char *error) {
			result.error = error ? error : "unknown Nexus page update error";
		}
		if(!result.succeeded)
			qWarning() << "Nexus OpenGL cache update failed:" << result.error.c_str();
		cache.completeDeviceUpdate(std::move(result));
	}
}

void GLNexusPageRenderer::execute(const DeviceUpdate &update) {
	switch(update.type) {
	case DeviceUpdateType::CreatePage:
		createPage(update);
		break;
	case DeviceUpdateType::UploadNode:
		uploadNode(update);
		break;
	case DeviceUpdateType::DropNode:
		break;
	case DeviceUpdateType::DestroyPage:
		destroyPage({update.model, update.page.id});
		break;
	}
}

void GLNexusPageRenderer::createPage(const DeviceUpdate &update) {
	if(!update.page.capacity)
		throw std::invalid_argument("cannot create an empty Nexus GPU page");
	const PageKey key{update.model, update.page.id};
	if(pages.count(key))
		throw std::logic_error("Nexus GPU page already exists");

	PageResources page;
	page.capacity = update.page.capacity;
	page.index_bytes_per_node = update.page.index_bytes_per_node;
	page.vertex_bytes_per_node = update.page.vertex_bytes_per_node;
	page.texture_size_exponent = update.page.texture_size_exponent;
	page.texture_count = update.page.texture_count;

	auto *gl = currentGLFunctions();
	ScopedVertexArray bound_array(gl, vertex_array);
	try {
		gl->glGenBuffers(1, &page.vertex_buffer);
		if(!page.vertex_buffer)
			throw std::runtime_error("could not allocate Nexus GPU vertex buffer");
		gl->glBindBuffer(GL_ARRAY_BUFFER, page.vertex_buffer);
		const uint64_t vertex_bytes = checkedMultiply(
			page.capacity, page.vertex_bytes_per_node,
			"Nexus GPU vertex page size overflows");
		gl->glBufferData(GL_ARRAY_BUFFER, glBufferSize(vertex_bytes), nullptr,
		                 GL_STATIC_DRAW);
		if(page.index_bytes_per_node) {
			gl->glGenBuffers(1, &page.index_buffer);
			if(!page.index_buffer)
				throw std::runtime_error("could not allocate Nexus GPU index buffer");
			gl->glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, page.index_buffer);
			const uint64_t index_bytes = checkedMultiply(
				page.capacity, page.index_bytes_per_node,
				"Nexus GPU index page size overflows");
			gl->glBufferData(GL_ELEMENT_ARRAY_BUFFER, glBufferSize(index_bytes),
			                 nullptr, GL_STATIC_DRAW);
		}
		if(page.texture_count) {
			if(page.texture_size_exponent >= 31)
				throw std::length_error("Nexus GPU texture dimensions overflow");
			const uint32_t size = uint32_t{1} << page.texture_size_exponent;
			const uint64_t layer_count = checkedMultiply(
				page.capacity, page.texture_count,
				"Nexus GPU texture layer count overflows");
			GLint max_layers = 0;
			gl->glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &max_layers);
			if(layer_count > static_cast<uint64_t>(max_layers) ||
			   layer_count > static_cast<uint64_t>(std::numeric_limits<GLsizei>::max()))
				throw std::length_error("Nexus GPU texture page exceeds array layer limit");
			GLint max_size = 0;
			gl->glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_size);
			if(size > static_cast<uint32_t>(max_size))
				throw std::length_error("Nexus GPU texture page exceeds texture size limit");

			gl->glGenTextures(1, &page.texture_array);
			if(!page.texture_array)
				throw std::runtime_error("could not allocate Nexus GPU texture array");
			gl->glBindTexture(GL_TEXTURE_2D_ARRAY, page.texture_array);
			gl->glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8,
			                 static_cast<GLsizei>(size), static_cast<GLsizei>(size),
			                 static_cast<GLsizei>(layer_count), 0, GL_RGBA,
			                 GL_UNSIGNED_BYTE, nullptr);
			gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
			gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_REPEAT);
		}
		checkGlError(gl, "creating Nexus GPU page");
		pages.emplace(key, page);
	} catch(...) {
		if(page.texture_array)
			gl->glDeleteTextures(1, &page.texture_array);
		if(page.index_buffer)
			gl->glDeleteBuffers(1, &page.index_buffer);
		if(page.vertex_buffer)
			gl->glDeleteBuffers(1, &page.vertex_buffer);
		throw;
	}
	gl->glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
	gl->glBindBuffer(GL_ARRAY_BUFFER, 0);
	gl->glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}

void GLNexusPageRenderer::uploadNode(const DeviceUpdate &update) {
	if(!update.source || update.node + 1 >= update.source->header.n_nodes)
		throw std::invalid_argument("Nexus GPU upload references an invalid model node");
	auto page_it = pages.find({update.model, update.page.id});
	if(page_it == pages.end())
		throw std::logic_error("Nexus GPU upload references a missing page");
	PageResources &page = page_it->second;
	if(update.slot >= page.capacity)
		throw std::out_of_range("Nexus GPU upload slot is out of range");

	const Nexus3D &model = *update.source;
	const uint64_t vertex_bytes = checkedMultiply(
		model.nodeVertexCount(update.node), model.header.signature.vertex.vertexSize(),
		"Nexus macronode vertex data size overflows");
	const uint64_t index_bytes = checkedMultiply(
		model.nodeFaceCount(update.node), model.header.signature.face.size(),
		"Nexus macronode index data size overflows");
	if(vertex_bytes > page.vertex_bytes_per_node ||
	   index_bytes > page.index_bytes_per_node)
		throw std::length_error("Nexus macronode exceeds its GPU page slot");
    if(index_bytes && model.header.signature.face.size() != 3*sizeof(uint16_t))
		throw std::runtime_error("OpenGL Nexus pages require 16-bit indices");
	const NodeData &node_data = model.nodedata[update.node];
	if(!node_data.memory)
		throw std::logic_error("Nexus GPU upload has no RAM macronode data");

	auto *gl = currentGLFunctions();
	ScopedVertexArray bound_array(gl, vertex_array);
	const uint64_t vertex_offset =
		checkedMultiply(update.slot, page.vertex_bytes_per_node,
		                "Nexus GPU vertex offset overflows");
	gl->glBindBuffer(GL_ARRAY_BUFFER, page.vertex_buffer);
	gl->glBufferSubData(GL_ARRAY_BUFFER, static_cast<GLintptr>(vertex_offset),
	                    glBufferSize(vertex_bytes), node_data.memory);
	if(index_bytes) {
		if(!page.index_buffer)
			throw std::logic_error("Nexus GPU page has no index buffer");
		const uint64_t index_offset =
			checkedMultiply(update.slot, page.index_bytes_per_node,
			                "Nexus GPU index offset overflows");
		gl->glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, page.index_buffer);
		gl->glBufferSubData(GL_ELEMENT_ARRAY_BUFFER,
		                    static_cast<GLintptr>(index_offset),
		                    glBufferSize(index_bytes), node_data.memory + vertex_bytes);
	}

	if(page.texture_count) {
		if(!page.texture_array)
			throw std::logic_error("Nexus GPU page has no texture array");
		const uint32_t size = uint32_t{1} << page.texture_size_exponent;
		std::vector<uint32_t> ids = textureIds(model, update.node);
		if(model.header.version == 5) {
			if(model.nxs5_base_color_slot >= 0 &&
			   static_cast<uint32_t>(model.nxs5_base_color_slot) >= page.texture_count)
				throw std::logic_error("NXS5 base-color slot exceeds the GPU texture group");
		} else if(ids.size() != page.texture_count) {
			throw std::logic_error("Nexus texture group does not match the GPU page layout");
		}
		gl->glBindTexture(GL_TEXTURE_2D_ARRAY, page.texture_array);
		for(uint32_t map = 0; map < ids.size(); ++map) {
			const uint32_t texture_id = ids[map];
			const TextureData &texture = model.texturedata[texture_id];
			if(!texture.memory || texture.width != size || texture.height != size)
				throw std::logic_error("Nexus texture data does not match its GPU page");
			uint32_t map_slot = map;
			if(model.header.version == 5) {
				if(model.nxs5_base_color_slot < 0)
					continue;
				map_slot = static_cast<uint32_t>(model.nxs5_base_color_slot);
			}
			const uint64_t layer = checkedMultiply(update.slot, page.texture_count,
			                                      "Nexus texture layer offset overflows") +
			                       map_slot;
			gl->glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0,
			                    static_cast<GLint>(layer),
			                    static_cast<GLsizei>(size), static_cast<GLsizei>(size),
			                    1, GL_RGBA, GL_UNSIGNED_BYTE, texture.memory);
		}
	}
	checkGlError(gl, "uploading Nexus macronode");
	gl->glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
	gl->glBindBuffer(GL_ARRAY_BUFFER, 0);
	gl->glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}

void GLNexusPageRenderer::destroyPage(const PageKey &key) {
	auto it = pages.find(key);
	if(it == pages.end())
		return;
	auto *gl = currentGLFunctions();
	if(it->second.texture_array)
		gl->glDeleteTextures(1, &it->second.texture_array);
	if(it->second.index_buffer)
		gl->glDeleteBuffers(1, &it->second.index_buffer);
	if(it->second.vertex_buffer)
		gl->glDeleteBuffers(1, &it->second.vertex_buffer);
	pages.erase(it);
}

void GLNexusPageRenderer::render(
	const RenderCommandList &commands, const CacheSnapshot &snapshot,
	const RenderSettings &settings, const std::vector<QMatrix4x4> &model_views,
	const QMatrix4x4 &projection, const QVector3D &light_direction,
	Rgba8 mesh_color, Stats &stats) {
	if(!initialized)
		throw std::logic_error("Nexus page renderer is not initialized");
	auto *gl = currentGLFunctions();
	ScopedVertexArray bound_array(gl, vertex_array);
	if(!program.bind())
		throw std::runtime_error("could not bind Nexus page shader program");
	ScopedProgramRelease release_program(program);
	program.setUniformValue("meshTexture", 0);
	program.setUniformValue("uLightDirection", light_direction);
	std::set<std::pair<uint64_t, uint32_t>> rendered_nodes;

	for(const RenderPageBatch &batch : commands.pages) {
		if(batch.instance >= model_views.size())
			throw std::out_of_range("Nexus render batch references an invalid instance");
		auto model_it = snapshot.models.find(batch.model);
		if(model_it == snapshot.models.end() || !model_it->second.model)
			throw std::out_of_range("Nexus render batch references a missing model");
		auto page_it = pages.find({batch.model, batch.page});
		if(page_it == pages.end())
			continue;
		const Nexus3D &model = *model_it->second.model;
		const Signature &signature = model.header.signature;
		const VertexElement &vertex_format = signature.vertex;
		const PageResources &page = page_it->second;
		const QMatrix4x4 &model_view = model_views[batch.instance];
		const RenderOptions options =
			settings.optionsFor(signature);

		gl->glBindBuffer(GL_ARRAY_BUFFER, page.vertex_buffer);
		gl->glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, page.index_buffer);
		const GLsizei stride = vertex_format.vertexSize();
		setAttribute(gl, 0, vertex_format.attributes[VertexElement::COORD], 3,
		             stride, vertex_format.componentOffset(VertexElement::COORD), false);
		setAttribute(gl, 1, options.draw_normals
		                         ? vertex_format.attributes[VertexElement::NORM]
		                         : Attribute{}, 3, stride,
		             vertex_format.componentOffset(VertexElement::NORM), true);
		setAttribute(gl, 2, options.draw_colors
		                         ? vertex_format.attributes[VertexElement::COLOR]
		                         : Attribute{}, 3, stride,
		             vertex_format.componentOffset(VertexElement::COLOR), true);
		setAttribute(gl, 3, options.draw_texcoords
		                         ? vertex_format.attributes[VertexElement::TEX]
		                         : Attribute{}, 2, stride,
		             vertex_format.componentOffset(VertexElement::TEX), true);

		program.setUniformValue("uMvp", projection * model_view);
		program.setUniformValue("uModelView", model_view);
		program.setUniformValue("uUseVertexColors", options.draw_colors);
		program.setUniformValue("uUseLighting", options.draw_normals);
		gl->glActiveTexture(GL_TEXTURE0);
		gl->glBindTexture(GL_TEXTURE_2D_ARRAY, page.texture_array);

		for(const RenderInterval &interval : batch.intervals) {
			if(interval.node >= model.header.n_nodes - 1)
				throw std::out_of_range("Nexus render interval references an invalid node");
			const bool use_texture = options.draw_textures &&
			                         interval.texture_layer != InvalidCacheLocation &&
			                         interval.texture < model.header.n_textures;
			program.setUniformValue("uUseTexture", use_texture);
			program.setUniformValue("uGenerateTexCoords",
			                        use_texture && !options.draw_texcoords);
			program.setUniformValue("uTextureLayer",
			                        static_cast<float>(interval.texture_layer));
			QMatrix4x4 texture_matrix;
			texture_matrix.setToIdentity();
			if(use_texture && model.textures) {
				texture_matrix = QMatrix4x4(model.textures[interval.texture].matrix);
			}
			program.setUniformValue("uTextureMatrix", texture_matrix);

			Rgba8 base_color = mesh_color;
			if(settings.mode & RenderSettings::PATCHES) {
				base_color = Rgba8{
					static_cast<uint8_t>(((interval.node % 16) * 135) % 127 + 127),
					static_cast<uint8_t>(((interval.node % 7) * 57) % 127 + 127),
					static_cast<uint8_t>(((interval.node % 11) * 171) % 63 + 63),
					255
				};
			}
			program.setUniformValue("uBaseColor", colorVector(base_color));
			if(rendered_nodes.emplace(batch.instance, interval.node).second)
				++stats.node_rendered;

			if(options.draw_triangles) {
				if(!interval.index_count)
					continue;
				if(interval.index_count >
				   static_cast<uint32_t>(std::numeric_limits<GLsizei>::max()))
					throw std::length_error("Nexus draw interval exceeds GLsizei");
				const uint64_t byte_offset = checkedMultiply(
					interval.first_index, sizeof(uint16_t),
					"Nexus render index offset overflows");
				gl->glDrawElementsBaseVertex(
					GL_TRIANGLES, static_cast<GLsizei>(interval.index_count),
					GL_UNSIGNED_SHORT, bufferOffset(byte_offset),
					static_cast<GLint>(interval.base_vertex));
				stats.instance_rendered += interval.index_count / 3;
			} else {
				if(!interval.vertex_count)
					continue;
				if(interval.vertex_count >
				   static_cast<uint32_t>(std::numeric_limits<GLsizei>::max()))
					throw std::length_error("Nexus point interval exceeds GLsizei");
				gl->glDrawArrays(GL_POINTS, interval.base_vertex,
				                 static_cast<GLsizei>(interval.vertex_count));
				stats.instance_rendered += interval.vertex_count;
			}
			++stats.patch_rendered;
		}
	}

	stats.rendered += stats.instance_rendered;
}

} // namespace nx
