#ifndef NX_GEOMETRY_CACHE_H
#define NX_GEOMETRY_CACHE_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <vector>

struct TextureData {
	const char *data;
	size_t size;
};

struct GeometryOffset {
	uint64_t index;
	uint64_t vertex;
};

class Page {
public:
	uint64_t index_size;
	uint64_t vertex_size;
	uint64_t texture_bytes_per_layer;

	uint32_t page_id;
	uint32_t capacity;
	uint32_t used;
	uint32_t first_empty;

	uint32_t texture_width;
	uint8_t texture_size_exponent;
	uint8_t texture_count;

	std::vector<bool> bins;

	Page(uint32_t page_id, uint32_t capacity, uint64_t index_size,
	     uint64_t vertex_size, uint8_t texture_size_exponent, uint8_t texture_count);
	virtual ~Page() = default;

	bool full() const { return used >= capacity; }
	GeometryOffset offset(uint32_t bin) const {
		return {index_size * bin, vertex_size * bin};
	}
	void clear(uint32_t bin);
	uint32_t setbin(const char *index_data, uint32_t index_data_size,
	                const char *vertex_data, uint32_t vertex_data_size,
	                const std::vector<TextureData> &textures);

	virtual void create(const char *index_data, const char *vertex_data,
	                    GeometryOffset offset, uint32_t bin,
	                    uint32_t index_size, uint32_t vertex_size,
	                    const std::vector<TextureData> &textures) = 0;
	virtual void remove(GeometryOffset offset, uint32_t bin) = 0;
};

class RamPage : public Page {
public:
	std::unique_ptr<char[]> index;
	std::unique_ptr<char[]> vertex;
	std::vector<std::unique_ptr<char[]>> textures;

	RamPage(uint32_t page_id, uint32_t capacity, uint64_t index_size,
	        uint64_t vertex_size, uint8_t texture_size_exponent, uint8_t texture_count);
	~RamPage() override;

	void create(const char *index_data, const char *vertex_data,
	            GeometryOffset offset, uint32_t bin, uint32_t index_size,
	            uint32_t vertex_size, const std::vector<TextureData> &textures) override;
	void remove(GeometryOffset offset, uint32_t bin) override;
};

class Cache {
public:
	using PageFactory = std::function<Page *(uint32_t, uint32_t, uint64_t,
	                                         uint64_t, uint8_t, uint8_t)>;

	uint64_t index_size;  //size of the index data per bin
	uint64_t vertex_size; //size of the vertex data per bin

	uint32_t capacity;    //number of bins in the cache
	uint32_t used;        //number of bins currently used
	uint32_t bins_per_page;

	uint32_t page_slots = 0;

	std::multimap<int, std::unique_ptr<Page>> pages; //grouped by texture size exponent
	std::map<uint32_t, Page *> page_by_id;

	Cache(uint32_t capacity, uint32_t bins_per_page,
	      uint64_t index_size, uint64_t vertex_size, PageFactory create_page);
	~Cache();
	Cache(const Cache &) = delete;
	Cache &operator=(const Cache &) = delete;

	uint32_t setBin(const char *index_data, uint32_t index_data_size,
	                const char *vertex_data, uint32_t vertex_data_size,
	                uint8_t texture_size_exponent,
	                const std::vector<TextureData> &textures);
	void clear(uint32_t bin);

private:
	PageFactory create_page;
};

#endif // NX_GEOMETRY_CACHE_H
