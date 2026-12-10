#include "gl_page.h"

#include "../../globalgl.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>

GPUPage::GPUPage(uint64_t capacity, uint64_t index_size, uint64_t vertex_size):
	Page(capacity, index_size, vertex_size) {
	if((index_size && capacity > static_cast<uint64_t>(std::numeric_limits<GLsizeiptr>::max()) / index_size) ||
	   (vertex_size && capacity > static_cast<uint64_t>(std::numeric_limits<GLsizeiptr>::max()) / vertex_size))
		throw std::length_error("GPU geometry page size exceeds OpenGL limits");

	auto *gl = currentGLFunctions();
	gl->glGenBuffers(1, &index);
	gl->glGenBuffers(1, &vertex);
	if(!index || !vertex) {
		if(index)
			gl->glDeleteBuffers(1, &index);
		if(vertex)
			gl->glDeleteBuffers(1, &vertex);
		throw std::runtime_error("failed to allocate GPU geometry page buffers");
	}

	gl->glBindBuffer(GL_ARRAY_BUFFER, index);
	gl->glBufferData(GL_ARRAY_BUFFER,
	                 static_cast<GLsizeiptr>(capacity * index_size),
	                 nullptr, GL_STATIC_DRAW);
	gl->glBindBuffer(GL_ARRAY_BUFFER, vertex);
	gl->glBufferData(GL_ARRAY_BUFFER,
	                 static_cast<GLsizeiptr>(capacity * vertex_size),
	                 nullptr, GL_STATIC_DRAW);
	gl->glBindBuffer(GL_ARRAY_BUFFER, 0);
}

GPUPage::~GPUPage() {
	if(index || vertex) {
		auto *gl = currentGLFunctions();
		if(index)
			gl->glDeleteBuffers(1, &index);
		if(vertex)
			gl->glDeleteBuffers(1, &vertex);
	}
}

void GPUPage::create(const char *index_data, const char *vertex_data,
                     GeometryOffset bin_offset, uint32_t index_data_size,
                     uint32_t vertex_data_size) {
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
}

void GPUPage::remove(GeometryOffset) {}

template class Cache<GPUPage>;
