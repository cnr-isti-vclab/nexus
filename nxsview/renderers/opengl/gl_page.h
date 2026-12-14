#ifndef NX_GL_PAGE_H
#define NX_GL_PAGE_H

#include "../geometry_cache.h"

#include <cstdint>
#include <vector>

class GPUPage : public Page {
public:
	uint32_t index = 0;
	uint32_t vertex = 0;
	std::vector<uint32_t> texture_arrays;

	GPUPage(uint32_t page_id, uint32_t capacity, uint64_t index_size,
	        uint64_t vertex_size, uint8_t texture_size_exponent, uint8_t texture_count);
	~GPUPage() override;

	void create(const char *index_data, const char *vertex_data,
	            GeometryOffset offset, uint32_t bin, uint32_t index_size,
	            uint32_t vertex_size, const std::vector<TextureData> &textures) override;
	void remove(GeometryOffset offset, uint32_t bin) override;
	uint32_t textureArrayId(size_t texture_index) const;
};

#endif // NX_GL_PAGE_H
