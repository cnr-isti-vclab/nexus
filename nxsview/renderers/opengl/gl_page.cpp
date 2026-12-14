#include "gl_page.h"

#include "../../globalgl.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>

GPUPage::GPUPage(uint32_t page_id, uint32_t capacity, uint64_t index_size,
                 uint64_t vertex_size, uint8_t texture_size_exponent,
                 uint8_t texture_count):
	Page(page_id, capacity, index_size, vertex_size,
	     texture_size_exponent, texture_count) {
	if((index_size && capacity > static_cast<uint64_t>(std::numeric_limits<GLsizeiptr>::max()) / index_size) ||
	   (vertex_size && capacity > static_cast<uint64_t>(std::numeric_limits<GLsizeiptr>::max()) / vertex_size))
		throw std::length_error("GPU geometry page size exceeds OpenGL limits");

	auto *gl = currentGLFunctions();
	if(texture_count) {
		GLint max_texture_size = 0;
		GLint max_array_layers = 0;
		gl->glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_texture_size);
		gl->glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &max_array_layers);
		if(max_texture_size <= 0 || max_array_layers <= 0 ||
		   texture_width > static_cast<uint32_t>(max_texture_size) ||
		   capacity > static_cast<uint64_t>(std::numeric_limits<GLsizei>::max()) ||
		   capacity > static_cast<uint64_t>(max_array_layers))
			throw std::length_error("GPU texture page dimensions exceed OpenGL limits");
	}

	try {
		gl->glGenBuffers(1, &index);
		gl->glGenBuffers(1, &vertex);
		if(!index || !vertex)
			throw std::runtime_error("failed to allocate GPU geometry page buffers");

		gl->glBindBuffer(GL_ARRAY_BUFFER, index);
		gl->glBufferData(GL_ARRAY_BUFFER,
		                 static_cast<GLsizeiptr>(capacity * index_size),
		                 nullptr, GL_STATIC_DRAW);
		gl->glBindBuffer(GL_ARRAY_BUFFER, vertex);
		gl->glBufferData(GL_ARRAY_BUFFER,
		                 static_cast<GLsizeiptr>(capacity * vertex_size),
		                 nullptr, GL_STATIC_DRAW);
		gl->glBindBuffer(GL_ARRAY_BUFFER, 0);

		texture_arrays.reserve(texture_count);
		for(size_t i = 0; i < texture_count; ++i) {
			uint32_t texture_array = 0;
			gl->glGenTextures(1, &texture_array);
			if(!texture_array)
				throw std::runtime_error("failed to allocate GPU texture page");
			texture_arrays.push_back(texture_array);
			gl->glBindTexture(GL_TEXTURE_2D_ARRAY, texture_array);
			gl->glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8,
			                 static_cast<GLsizei>(texture_width),
			                 static_cast<GLsizei>(texture_width),
			                 static_cast<GLsizei>(capacity), 0,
			                 GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
			gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		}
		gl->glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
	} catch(...) {
		gl->glBindBuffer(GL_ARRAY_BUFFER, 0);
		gl->glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
		if(!texture_arrays.empty())
			gl->glDeleteTextures(static_cast<GLsizei>(texture_arrays.size()),
			                     texture_arrays.data());
		if(index)
			gl->glDeleteBuffers(1, &index);
		if(vertex)
			gl->glDeleteBuffers(1, &vertex);
		index = vertex = 0;
		texture_arrays.clear();
		throw;
	}
}

GPUPage::~GPUPage() {
	if(index || vertex || !texture_arrays.empty()) {
		auto *gl = currentGLFunctions();
		if(index)
			gl->glDeleteBuffers(1, &index);
		if(vertex)
			gl->glDeleteBuffers(1, &vertex);
		if(!texture_arrays.empty())
			gl->glDeleteTextures(static_cast<GLsizei>(texture_arrays.size()),
			                     texture_arrays.data());
	}
}

void GPUPage::create(const char *index_data, const char *vertex_data,
                     GeometryOffset bin_offset, uint32_t bin,
                     uint32_t index_data_size, uint32_t vertex_data_size,
                     const std::vector<TextureData> &textures) {
	auto *gl = currentGLFunctions();
	if(index_data_size) {
		gl->glBindBuffer(GL_ARRAY_BUFFER, index);
		gl->glBufferSubData(GL_ARRAY_BUFFER,
		                    static_cast<GLintptr>(bin_offset.index),
		                    index_data_size, index_data);
	}
	if(vertex_data_size) {
		gl->glBindBuffer(GL_ARRAY_BUFFER, vertex);
		gl->glBufferSubData(GL_ARRAY_BUFFER,
		                    static_cast<GLintptr>(bin_offset.vertex),
		                    vertex_data_size, vertex_data);
	}
	gl->glBindBuffer(GL_ARRAY_BUFFER, 0);
	for(size_t i = 0; i < textures.size(); ++i) {
		gl->glBindTexture(GL_TEXTURE_2D_ARRAY, texture_arrays[i]);
		gl->glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0,
		                    static_cast<GLint>(bin),
		                    static_cast<GLsizei>(texture_width),
		                    static_cast<GLsizei>(texture_width), 1,
		                    GL_RGBA, GL_UNSIGNED_BYTE, textures[i].data);
	}
	gl->glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
}

void GPUPage::remove(GeometryOffset, uint32_t) {}

uint32_t GPUPage::textureArrayId(size_t texture_index) const {
	if(texture_index >= texture_arrays.size())
		throw std::out_of_range("GPU page texture index is out of range");
	return texture_arrays[texture_index];
}
