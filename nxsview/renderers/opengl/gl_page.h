#ifndef NX_GL_PAGE_H
#define NX_GL_PAGE_H

#include "../geometry_cache.h"

#include <cstdint>
#include <vector>

class GPUPage : public Page {
public:
	uint32_t index = 0;
	uint32_t vertex = 0;

	GPUPage(uint64_t capacity, uint64_t index_size, uint64_t vertex_size);
	~GPUPage() override;

	void create(const char *index_data, const char *vertex_data,
	            GeometryOffset offset, uint32_t index_size,
	            uint32_t vertex_size) override;
	void remove(GeometryOffset offset) override;
};

#endif // NX_GL_PAGE_H
