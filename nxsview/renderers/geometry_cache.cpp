#include "geometry_cache.h"

#include <cstring>
#include <limits>
#include <stdexcept>

Page::Page(uint64_t capacity, uint64_t index_size, uint64_t vertex_size):
	capacity(capacity), used(0), index_size(index_size),
	vertex_size(vertex_size), first_empty(0), bins(capacity, false) {
	if(!capacity)
		throw std::invalid_argument("geometry page capacity must be positive");
}

void Page::clear(uint32_t bin) {
	if(bin >= bins.size())
		throw std::out_of_range("geometry page bin index is out of range");
	if(!bins[bin])
		return;

	remove(offset(bin));
	bins[bin] = false;
	--used;
	first_empty = std::min<uint64_t>(first_empty, bin);
}

uint32_t Page::setbin(const char *index_data, uint32_t index_data_size,
                      const char *vertex_data, uint32_t vertex_data_size) {
	if(index_data_size > index_size || vertex_data_size > vertex_size)
		throw std::length_error("geometry data exceeds the page bin capacity");
	if((index_data_size && !index_data) || (vertex_data_size && !vertex_data))
		throw std::invalid_argument("missing geometry bin data");
	if(full())
		throw std::length_error("geometry page is full");

	while(first_empty < bins.size() && bins[first_empty])
		++first_empty;
	if(first_empty >= bins.size() ||
	   first_empty > std::numeric_limits<uint32_t>::max())
		throw std::length_error("geometry page bin index exceeds uint32_t");

	const auto bin = static_cast<uint32_t>(first_empty);
	create(index_data, vertex_data, offset(bin), index_data_size, vertex_data_size);
	bins[bin] = true;
	++used;
	while(first_empty < bins.size() && bins[first_empty])
		++first_empty;
	return bin;
}

RamPage::RamPage(uint64_t capacity, uint64_t index_size, uint64_t vertex_size):
	Page(capacity, index_size, vertex_size) {
	if((index_size && capacity > std::numeric_limits<size_t>::max() / index_size) ||
	   (vertex_size && capacity > std::numeric_limits<size_t>::max() / vertex_size))
		throw std::length_error("RAM geometry page size overflows");

	if(index_size)
		index = new char[static_cast<size_t>(capacity * index_size)];
	if(vertex_size)
		vertex = new char[static_cast<size_t>(capacity * vertex_size)];
}

RamPage::~RamPage() {
	delete[] index;
	delete[] vertex;
}

void RamPage::create(const char *index_data, const char *vertex_data,
                     GeometryOffset offset, uint32_t index_data_size,
                     uint32_t vertex_data_size) {
	if(index_data_size)
		std::memcpy(index + offset.index, index_data, index_data_size);
	if(vertex_data_size)
		std::memcpy(vertex + offset.vertex, vertex_data, vertex_data_size);
}

void RamPage::remove(GeometryOffset) {}

template class Cache<RamPage>;
