#ifndef NX_GEOMETRY_CACHE_H
#define NX_GEOMETRY_CACHE_H

#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

struct GeometryOffset {
	uint64_t index;
	uint64_t vertex;
};

class Page {
public:
	uint64_t capacity;
	uint64_t used;
	uint64_t index_size;
	uint64_t vertex_size;
	uint64_t first_empty;
	std::vector<bool> bins;

	Page(uint64_t capacity, uint64_t index_size, uint64_t vertex_size);
	virtual ~Page() = default;

	bool full() const { return used >= capacity; }
	GeometryOffset offset(uint32_t bin) const {
		return {index_size * bin, vertex_size * bin};
	}
	void clear(uint32_t bin);
	uint32_t setbin(const char *index_data, uint32_t index_data_size,
	                const char *vertex_data, uint32_t vertex_data_size);

	virtual void create(const char *index_data, const char *vertex_data,
	                    GeometryOffset offset, uint32_t index_size,
	                    uint32_t vertex_size) = 0;
	virtual void remove(GeometryOffset offset) = 0;
};

class RamPage : public Page {
public:
	char *index = nullptr;
	char *vertex = nullptr;

	RamPage(uint64_t capacity, uint64_t index_size, uint64_t vertex_size);
	~RamPage() override;

	void create(const char *index_data, const char *vertex_data,
	            GeometryOffset offset, uint32_t index_size,
	            uint32_t vertex_size) override;
	void remove(GeometryOffset offset) override;
};

template<class PageType>
class Cache {
public:
	uint64_t capacity;    //bumber of bins in the cache
	uint64_t used;        //number of bins currently used
	uint64_t page_size;   //number of bins per page
	uint64_t index_size;  //size of the index data per bin
	uint64_t vertex_size; //size of the vertex data per bin
	uint64_t bins_per_page;
	uint64_t first_empty; //index of the first empty page in the cache

	std::vector<PageType> pages;

	Cache(uint64_t capacity, uint64_t page_size,
	      uint64_t index_size, uint64_t vertex_size):
		capacity(capacity), used(0), page_size(page_size),
		index_size(index_size), vertex_size(vertex_size),
		bins_per_page(page_size), first_empty(0) {
		if(!page_size)
			throw std::invalid_argument("geometry cache page size must be positive");
	}

	uint32_t setBin(const char *index_data, uint32_t index_data_size,
	                const char *vertex_data, uint32_t vertex_data_size) {
		if(index_data_size > index_size || vertex_data_size > vertex_size)
			throw std::length_error("geometry data exceeds the cache bin capacity");

		uint64_t page_index = first_empty;
		while(page_index < pages.size() && pages[page_index].full())
			++page_index;

		if(page_index == pages.size()) {
			const uint64_t first_bin = page_index * page_size;
			if(first_bin >= capacity)
				throw std::length_error("geometry cache is full");
			const uint64_t page_capacity =
				std::min(page_size, capacity - first_bin);
			pages.emplace_back(page_capacity, index_size, vertex_size);
		}

		const uint32_t local_bin = pages[page_index].setbin(
			index_data, index_data_size, vertex_data, vertex_data_size);
		const uint64_t global_bin = page_index * bins_per_page + local_bin;

		++used;
		first_empty = page_index;
		while(first_empty < pages.size() && pages[first_empty].full())
			++first_empty;
		return static_cast<uint32_t>(global_bin);
	}

	void clear(uint32_t bin) {

		const uint64_t page_index = bin / bins_per_page;
		const uint32_t local_bin = static_cast<uint32_t>(bin % bins_per_page);
		if(page_index >= pages.size() || local_bin >= pages[page_index].capacity)
			throw std::out_of_range("invalid geometry cache bin");

		const bool was_used = pages[page_index].bins[local_bin];
		pages[page_index].clear(local_bin);
		if(was_used) {
			--used;
			first_empty = std::min(first_empty, page_index);
		}
	}
};

#endif // NX_GEOMETRY_CACHE_H
