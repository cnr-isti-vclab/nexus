#include "geometry_cache.h"

#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>

namespace {

uint32_t textureWidth(uint8_t exponent) {
	if(exponent >= std::numeric_limits<uint32_t>::digits)
		throw std::invalid_argument("texture size exponent is too large");
	return uint32_t{1} << exponent;
}

uint64_t textureBytesPerLayer(uint32_t width) {
	const uint64_t width64 = width;
	if(width64 > std::numeric_limits<uint64_t>::max() / width64 / 4)
		throw std::length_error("texture layer size overflows");
	return width64 * width64 * 4;
}

} // namespace

Cache::Cache(uint32_t capacity, uint32_t bins_per_page,
             uint64_t index_size, uint64_t vertex_size,
             PageFactory create_page):
	capacity(capacity), used(0), bins_per_page(bins_per_page),
	index_size(index_size), vertex_size(vertex_size),
	create_page(std::move(create_page)) {
	if(!bins_per_page)
		throw std::invalid_argument("geometry cache page size must be positive");
	if(!this->create_page)
		throw std::invalid_argument("geometry cache page factory is required");
}

Cache::~Cache() = default;

uint32_t Cache::setBin(const char *index_data, uint32_t index_data_size,
                       const char *vertex_data, uint32_t vertex_data_size,
                       uint8_t texture_size_exponent,
                       const std::vector<TextureData> &textures) {
	if(index_data_size > index_size || vertex_data_size > vertex_size)
		throw std::length_error("geometry data exceeds the cache bin capacity");
	if((index_data_size && !index_data) || (vertex_data_size && !vertex_data))
		throw std::invalid_argument("missing geometry bin data");
	if(textures.size() > std::numeric_limits<uint8_t>::max())
		throw std::length_error("texture group exceeds uint8_t texture count");
	const uint64_t texture_bytes =
		textureBytesPerLayer(textureWidth(texture_size_exponent));
	for(const TextureData &texture : textures) {
		if(!texture.data || texture.size != texture_bytes)
			throw std::invalid_argument("texture data does not match its power-of-two dimensions");
	}

	const auto [begin, end] = pages.equal_range(texture_size_exponent);
	for(auto page_it = begin; page_it != end; ++page_it) {
		Page *page = page_it->second.get();
		if(page->texture_count != textures.size() || page->full())
			continue;
		const uint32_t local_bin = page->setbin(
			index_data, index_data_size, vertex_data, vertex_data_size, textures);
		const uint64_t global_bin =
			static_cast<uint64_t>(page->page_id) * bins_per_page + local_bin;
		if(global_bin > std::numeric_limits<uint32_t>::max()) {
			page->clear(local_bin);
			throw std::length_error("geometry cache bin index exceeds uint32_t");
		}
		++used;
		return static_cast<uint32_t>(global_bin);
	}

	if(page_slots >= capacity)
		throw std::length_error("geometry cache is full");
	const uint32_t page_capacity = std::min(bins_per_page, capacity - page_slots);

	const uint32_t page_id = static_cast<uint32_t>(page_slots / bins_per_page);
	std::unique_ptr<Page> page(create_page(
		page_id, page_capacity, index_size, vertex_size,
		texture_size_exponent, static_cast<uint8_t>(textures.size())));
	if(!page)
		throw std::runtime_error("geometry cache page factory returned null");

	Page *page_pointer = page.get();
	auto inserted = pages.emplace(texture_size_exponent, std::move(page));
	try {
		page_by_id.emplace(page_id, page_pointer);
	} catch(...) {
		pages.erase(inserted);
		throw;
	}
	page_slots += page_capacity;

	const uint32_t local_bin = page_pointer->setbin(
		index_data, index_data_size, vertex_data, vertex_data_size, textures);
	++used;
	return static_cast<uint32_t>(
		static_cast<uint64_t>(page_id) * bins_per_page + local_bin);
}

void Cache::clear(uint32_t bin) {
	if(!bins_per_page)
		throw std::out_of_range("invalid geometry cache bin");
	const uint32_t page_id = bin / bins_per_page;
	const uint32_t local_bin = static_cast<uint32_t>(bin % bins_per_page);
	const auto page_it = page_by_id.find(page_id);
	if(page_it == page_by_id.end() || local_bin >= page_it->second->capacity)
		throw std::out_of_range("invalid geometry cache bin");

	Page *page = page_it->second;
	const bool was_used = page->bins[local_bin];
	page->clear(local_bin);
	if(was_used)
		--used;
}

Page::Page(uint32_t page_id, uint32_t capacity, uint64_t index_size,
           uint64_t vertex_size, uint8_t texture_size_exponent,
           uint8_t texture_count):
	page_id(page_id), capacity(capacity), used(0), index_size(index_size),
	vertex_size(vertex_size),
	texture_bytes_per_layer(textureBytesPerLayer(textureWidth(texture_size_exponent))),
	texture_width(textureWidth(texture_size_exponent)),
	texture_size_exponent(texture_size_exponent), texture_count(texture_count),
	first_empty(0), bins(capacity, false) {
	if(!capacity)
		throw std::invalid_argument("geometry page capacity must be positive");
}

void Page::clear(uint32_t bin) {
	if(bin >= bins.size())
		throw std::out_of_range("geometry page bin index is out of range");
	if(!bins[bin])
		return;

	remove(offset(bin), bin);
	bins[bin] = false;
	--used;
	first_empty = std::min(first_empty, bin);
}

uint32_t Page::setbin(const char *index_data, uint32_t index_data_size,
                      const char *vertex_data, uint32_t vertex_data_size,
                      const std::vector<TextureData> &textures) {
	if(index_data_size > index_size || vertex_data_size > vertex_size)
		throw std::length_error("geometry data exceeds the page bin capacity");
	if((index_data_size && !index_data) || (vertex_data_size && !vertex_data))
		throw std::invalid_argument("missing geometry bin data");
	if(textures.size() != texture_count)
		throw std::invalid_argument("texture group count does not match the page");
	for(const TextureData &texture : textures) {
		if(!texture.data || texture.size != texture_bytes_per_layer)
			throw std::invalid_argument("texture data does not match the page dimensions");
	}
	if(full())
		throw std::length_error("geometry page is full");

	while(first_empty < bins.size() && bins[first_empty])
		++first_empty;
	if(first_empty >= bins.size())
		throw std::length_error("geometry page bin index exceeds uint32_t");

	const auto bin = static_cast<uint32_t>(first_empty);
	create(index_data, vertex_data, offset(bin), bin,
	       index_data_size, vertex_data_size, textures);
	bins[bin] = true;
	++used;
	while(first_empty < bins.size() && bins[first_empty])
		++first_empty;
	return bin;
}

RamPage::RamPage(uint32_t page_id, uint32_t capacity, uint64_t index_size,
                 uint64_t vertex_size, uint8_t texture_size_exponent,
                 uint8_t texture_count):
	Page(page_id, capacity, index_size, vertex_size,
	     texture_size_exponent, texture_count) {
	if((index_size && capacity > std::numeric_limits<size_t>::max() / index_size) ||
	   (vertex_size && capacity > std::numeric_limits<size_t>::max() / vertex_size))
		throw std::length_error("RAM geometry page size overflows");

	if(texture_count &&
	   capacity > std::numeric_limits<size_t>::max() / texture_bytes_per_layer)
		throw std::length_error("RAM texture page size overflows");

	textures.reserve(texture_count);
	for(size_t i = 0; i < texture_count; ++i)
		textures.emplace_back(new char[static_cast<size_t>(capacity * texture_bytes_per_layer)]);

	if(index_size)
		index.reset(new char[static_cast<size_t>(capacity * index_size)]);
	if(vertex_size)
		vertex.reset(new char[static_cast<size_t>(capacity * vertex_size)]);
}

RamPage::~RamPage() = default;

void RamPage::create(const char *index_data, const char *vertex_data,
                     GeometryOffset bin_offset, uint32_t bin,
                     uint32_t index_data_size, uint32_t vertex_data_size,
                     const std::vector<TextureData> &texture_data) {
	if(index_data_size)
		std::memcpy(index.get() + bin_offset.index, index_data, index_data_size);
	if(vertex_data_size)
		std::memcpy(vertex.get() + bin_offset.vertex, vertex_data, vertex_data_size);
	for(size_t i = 0; i < texture_data.size(); ++i)
		std::memcpy(textures[i].get() + bin * texture_bytes_per_layer,
		            texture_data[i].data, texture_data[i].size);
}

void RamPage::remove(GeometryOffset, uint32_t) {}
