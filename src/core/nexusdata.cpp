/*
Nexus

Copyright(C) 2012 - Federico Ponchio
ISTI - Italian National Research Council - Visual Computing Lab

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License (http://www.gnu.org/licenses/gpl.txt)
for more details.
*/
#define _FILE_OFFSET_BITS 64

#include "nexusdata.h"
#include "qtnexusfile.h"
#include "json.hpp"
#include <QImage>
//#include <vcg/space/line3.h>
//#include <vcg/space/intersection3.h>
//#include <vcg/space/sphere3.h>

#include <corto/decoder.h>

//#if _MSC_VER >= 1800
#include <random>
//#endif

#include <algorithm>
#include <bit>
#include <iostream>
#include <limits>
#include <stdexcept>
using namespace std;
//using namespace vcg;
using namespace nx;

namespace {

constexpr char NXS5Magic[4] = {'n', 'x', 's', '\n'};
constexpr uint32_t NXS5MacronodeRecordSize = 60;
constexpr uint32_t NXS5EdgeRecordSize = 8;

uint16_t readU16(const char *&data) {
	const uint16_t value = static_cast<uint8_t>(data[0]) |
		(static_cast<uint16_t>(static_cast<uint8_t>(data[1])) << 8);
	data += 2;
	return value;
}

uint32_t readU32(const char *&data) {
	uint32_t value = 0;
	for(int i = 0; i < 4; ++i)
		value |= static_cast<uint32_t>(static_cast<uint8_t>(data[i])) << (i * 8);
	data += 4;
	return value;
}

uint64_t readU64(const char *&data) {
	uint64_t value = 0;
	for(int i = 0; i < 8; ++i)
		value |= static_cast<uint64_t>(static_cast<uint8_t>(data[i])) << (i * 8);
	data += 8;
	return value;
}

float readF32(const char *&data) {
	return std::bit_cast<float>(readU32(data));
}

int attributeComponent(const std::string& name, bool vertex) {
	static const std::array<const char *, 8> vertex_names = {
		"position", "normal", "color", "texcoord", "data0", "data1", "data2", "data3"
	};
	static const std::array<const char *, 8> face_names = {
		"index", "normal", "color", "texcoord", "data0", "data1", "data2", "data3"
	};
	const auto& names = vertex ? vertex_names : face_names;
	for(unsigned int i = 0; i < names.size(); ++i)
		if(name == names[i])
			return static_cast<int>(i);
	return -1;
}

Attribute::Type attributeType(const std::string& type) {
	if(type == "int8") return Attribute::BYTE;
	if(type == "uint8") return Attribute::UNSIGNED_BYTE;
	if(type == "int16") return Attribute::SHORT;
	if(type == "uint16") return Attribute::UNSIGNED_SHORT;
	if(type == "int32") return Attribute::INT;
	if(type == "uint32") return Attribute::UNSIGNED_INT;
	if(type == "float32") return Attribute::FLOAT;
	if(type == "float64") return Attribute::DOUBLE;
	throw std::runtime_error("unsupported NXS5 attribute type: " + type);
}

void parseSignature(const nlohmann::json& json, Signature& signature) {
	const auto parseElement = [&](const char *key, bool vertex) {
		const auto& attributes = json.at(key);
		if(!attributes.is_array())
			throw std::runtime_error(std::string("invalid NXS5 signature ") + key);
		for(const auto& item : attributes) {
			const int component = attributeComponent(item.at("name").get<std::string>(), vertex);
			const unsigned int count = item.at("components").get<unsigned int>();
			if(component < 0 || count == 0 || count > std::numeric_limits<uint8_t>::max())
				throw std::runtime_error("invalid NXS5 signature component");
			Attribute attribute(attributeType(item.at("type").get<std::string>()),
								static_cast<uint8_t>(count));
			if(vertex)
				signature.vertex.setComponent(static_cast<unsigned int>(component), attribute);
			else
				signature.face.setComponent(static_cast<unsigned int>(component), attribute);
		}
	};

	parseElement("vertex", true);
	parseElement("face", false);
	signature.flags = Signature::INTERLEAVED;
}

void validateHeader(const nx::Header &header) {
	if(header.magic != NEXUS_FORMAT_MAGIC &&
	   header.magic != NEXUS_PREVIOUS_FORMAT_MAGIC &&
	   header.magic != NEXUS_LEGACY_MAGIC)
		throw std::runtime_error("could not read header, probably not a nexus file");
	if(header.version < NEXUS_LEGACY_FORMAT_VERSION)
		throw std::runtime_error("Nexus file format version " + std::to_string(header.version) +
		                         " is older than the supported version " +
		                         std::to_string(NEXUS_LEGACY_FORMAT_VERSION));
	if(header.version > NEXUS_FORMAT_VERSION)
		throw std::runtime_error("Nexus file format version " + std::to_string(header.version) +
		                         " is newer than the supported version " +
		                         std::to_string(NEXUS_FORMAT_VERSION));
	const uint32_t expected_magic = header.version == NEXUS_FORMAT_VERSION
		? NEXUS_FORMAT_MAGIC
		: header.version == NEXUS_PREVIOUS_FORMAT_VERSION
			? NEXUS_PREVIOUS_FORMAT_MAGIC
			: NEXUS_LEGACY_MAGIC;
	if(header.magic != expected_magic)
		throw std::runtime_error("Nexus file magic does not match its format version");
}

} // namespace

uint16_t *NodeData::faces(Signature &sig, uint32_t nvert, char *mem) {
	return (uint16_t  *)(mem + nvert*sig.vertex.vertexSize());
}


NexusData::NexusData():
	nodes(0), patches(0), textures(0), nodedata(0), texturedata(0), nroots(0),
	loaded(false) {
	file = new QTNexusFile();
}

NexusData::~NexusData() {
	close();
	delete file;
}

void NexusData::loadImageFromData(TextureData &data, int textureIndex) {
	if(header.version == 5) {
		if(!data.memory || !data.encoded_size ||
		   data.encoded_size > static_cast<uint32_t>(std::numeric_limits<int>::max()))
			throw std::runtime_error("invalid NXS5 encoded texture data");
		QImage img;
		if(!img.loadFromData(reinterpret_cast<const uchar *>(data.memory),
							 static_cast<int>(data.encoded_size)))
			throw std::runtime_error("failed loading NXS5 texture");
		if(img.width() != static_cast<int>(data.width) ||
		   img.height() != static_cast<int>(data.height))
			throw std::runtime_error("NXS5 texture dimensions do not match the macronode record");
		img = img.convertToFormat(QImage::Format_RGBA8888);
		if(img.isNull())
			throw std::runtime_error("could not convert NXS5 texture to RGBA");
		const int width = img.width();
		const int height = img.height();
		const size_t line_size = static_cast<size_t>(width) * 4;
		if(height && line_size > std::numeric_limits<size_t>::max() /
			static_cast<size_t>(height))
			throw std::runtime_error("NXS5 texture dimensions overflow memory size");
		const size_t image_size = line_size * static_cast<size_t>(height);
		char *rgba_data = new char[image_size];
		if(data.memory_owned)
			delete []data.memory;
		data.memory = rgba_data;
		data.memory_owned = true;
		data.encoded_size = 0;
		data.width = static_cast<uint32_t>(width);
		data.height = static_cast<uint32_t>(height);
		for(int y = 0; y < height; ++y) {
			char *destination = data.memory + line_size * (height - y - 1);
			memcpy(destination, img.scanLine(y), line_size);
		}
		return;
	}

	Texture &texture = textures[textureIndex];
	if(header.signature.isDeepzoom()) {
		std::lock_guard<std::mutex> file_locker(file_mutex);
		data.memory = file->loadDZTex(textureIndex);
	} else {
		std::lock_guard<std::mutex> file_locker(file_mutex);
		data.memory = reinterpret_cast<char *>(
			file->map(texture.getBeginOffset(), texture.getSize()));
	}
	if(!data.memory) {
		std::cerr << "Failed mapping texture data" << std::endl;
		exit(0);
	}
	data.memory_owned = false;
	QImage img;
	const bool success = img.loadFromData(reinterpret_cast<uchar *>(data.memory),
										 texture.getSize());
	if(header.signature.isDeepzoom()) {
		std::lock_guard<std::mutex> file_locker(file_mutex);
		file->dropDZTex(data.memory);
	} else {
		std::lock_guard<std::mutex> file_locker(file_mutex);
		file->unmap(reinterpret_cast<uchar *>(data.memory));
	}

	if(!success) {
		std::cerr << "Failed loading texture" << std::endl;
		exit(0);
	}

	img = img.convertToFormat(QImage::Format_RGBA8888);
	data.width = img.width();
	data.height = img.height();

	const int image_size = data.width * data.height * 4;
	data.memory = new char[image_size];
	data.memory_owned = true;

	const int line_size = img.width() * 4;
	char *destination = data.memory + line_size * (img.height() - 1);
	for(int y = 0; y < img.height(); ++y) {
		memcpy(destination, img.scanLine(y), line_size);
		destination -= line_size;
	}
}

bool NexusData::open(const char *_uri) {

	file->setFileName(_uri);
	if(!file->open(NexusFile::Read))
		//file = fopen(_uri, "rb+");
		//if(!file)
		return false;
	loadHeader();
	loadIndex();
	return true;
}

void NexusData::close() {
	flush();
}

void NexusData::flush() {
	if(nodes && nodedata) {
		for(unsigned int i = 0; i < header.n_nodes; i++)
			if(nodedata[i].memory)
				dropRam(i);
	}
	if(texturedata) {
		for(unsigned int i = 0; i < header.n_textures; i++) {
			TextureData &data = texturedata[i];
			if(!data.memory)
				continue;
			if(data.memory_owned)
				delete []data.memory;
			else if(header.signature.isDeepzoom())
				file->dropDZTex(data.memory);
			else
				file->unmap((unsigned char *)data.memory);
			data.memory = NULL;
			data.memory_owned = false;
			data.encoded_size = 0;
		}
	}
	delete []nodes;
	nodes = NULL;
	delete []patches;
	patches = NULL;
	delete []textures;
	textures = NULL;
	delete []nodedata;
	nodedata = NULL;
	delete []texturedata;
	texturedata = NULL;
	nxs5_macronodes.clear();
	nxs5_index_offset = Header::serializedSize();
	nxs5_minor_version = 0;
	nxs5_geometry_compressed = false;
	nxs5_base_color_slot = -1;
	nxs5_texture_slot_count = 0;
}

void NexusData::loadHeader() {
	char prefix[12];
	if(!file->seek(0) || file->read(prefix, sizeof(prefix)) != sizeof(prefix))
		throw std::runtime_error("could not read header, file too short");

	if(std::memcmp(prefix, NXS5Magic, sizeof(NXS5Magic)) == 0) {
		const char *cursor = prefix + 4;
		const uint16_t major = readU16(cursor);
		const uint16_t minor = readU16(cursor);
		const uint32_t json_size = readU32(cursor);
		if(major != 5 || minor > 2)
			throw std::runtime_error("unsupported NXS5 version " + std::to_string(major) +
								 "." + std::to_string(minor));
		std::vector<char> buffer(12 + static_cast<size_t>(json_size));
		std::memcpy(buffer.data(), prefix, sizeof(prefix));
		if(json_size && file->read(buffer.data() + 12, json_size) != json_size)
			throw std::runtime_error("could not read NXS5 JSON header");
		loadHeader(buffer.data(), buffer.size());
		return;
	}

	char buffer[Header::serializedSize()];
	if(!file->seek(0) || file->read(buffer, Header::serializedSize()) !=
		static_cast<int>(Header::serializedSize()))
		throw std::runtime_error("could not read header, file too short");
	header.deserialize(buffer);
	validateHeader(header);
	nxs5_index_offset = Header::serializedSize();
}

void NexusData::loadHeader(char *buffer) {
	loadHeader(buffer, Header::serializedSize());
}

void NexusData::loadHeader(const char *buffer, size_t buffer_size) {
	nxs5_macronodes.clear();
	nxs5_minor_version = 0;
	nxs5_geometry_compressed = false;
	nxs5_base_color_slot = -1;
	nxs5_texture_slot_count = 0;
	if(buffer_size >= 4 && std::memcmp(buffer, NXS5Magic, sizeof(NXS5Magic)) == 0) {
		if(buffer_size < 12)
			throw std::runtime_error("NXS5 header prefix is truncated");
		const char *cursor = buffer + 4;
		const uint16_t major = readU16(cursor);
		const uint16_t minor = readU16(cursor);
		const uint32_t json_size = readU32(cursor);
		if(major != 5 || minor > 2)
			throw std::runtime_error("unsupported NXS5 version " + std::to_string(major) +
								 "." + std::to_string(minor));
		nxs5_minor_version = minor;
		if(json_size > buffer_size - 12)
			throw std::runtime_error("NXS5 JSON header is truncated");

		try {
			const auto json = nlohmann::json::parse(buffer + 12, buffer + 12 + json_size);
			header.magic = 0x0a73786e;
			header.version = 5;
			header.nvert = json.at("nvert").get<uint64_t>();
			header.nface = json.at("nface").get<uint64_t>();
			header.n_nodes = json.at("n_macronodes").get<uint32_t>();
			header.n_patches = json.at("n_macroedges").get<uint32_t>();
			header.n_textures = 0;
			header.sphere = Sphere(Vector3f{0.0f, 0.0f, 0.0f}, 0.0f);
			parseSignature(json.at("signature"), header.signature);

			const std::string geometry_compression =
				json.value("geometry_compression", std::string("none"));
			if(geometry_compression != "none" && geometry_compression != "corto")
				throw std::runtime_error("unsupported NXS5 geometry compression: " +
										 geometry_compression);
			if(geometry_compression == "corto" && minor < 1)
				throw std::runtime_error("Corto-compressed NXS5 geometry requires version 5.1");
			nxs5_geometry_compressed = geometry_compression == "corto";
			nxs5_base_color_slot = -1;
			const auto& texture_slots = json.at("texture_slots");
			if(!texture_slots.is_array())
				throw std::runtime_error("invalid NXS5 texture slot list");
			nxs5_texture_slot_count = static_cast<uint32_t>(texture_slots.size());
			for(size_t i = 0; i < texture_slots.size(); ++i)
				if(texture_slots[i].get<std::string>() == "base_color") {
					nxs5_base_color_slot = static_cast<int>(i);
					break;
				}
			if(nxs5_base_color_slot >= 0 && header.n_nodes)
				header.n_textures = header.n_nodes - 1;
			nxs5_index_offset = 12 + json_size;
		} catch(const std::exception& error) {
			throw std::runtime_error(std::string("invalid NXS5 JSON header: ") + error.what());
		}
		return;
	}

	if(buffer_size < Header::serializedSize())
		throw std::runtime_error("could not read header, file too short");
	header.deserialize(buffer);
	validateHeader(header);
	nxs5_index_offset = Header::serializedSize();
}

void NexusData::countRoots() {
	//find number of roots:
	nroots = header.n_nodes;
	for(uint32_t j = 0; j < nroots; j++) {
		for(uint32_t i = nodes[j].first_patch; i < nodes[j].last_patch(); i++)
			if(patches[i].node < nroots)
				nroots = patches[i].node;
	}
}

uint64_t NexusData::indexSize() {
	if(header.version == 5)
		return static_cast<uint64_t>(header.n_nodes) * NXS5MacronodeRecordSize +
			   static_cast<uint64_t>(header.n_patches) * NXS5EdgeRecordSize;
	return header.n_nodes * sizeof(Node) +
			header.n_patches * sizeof(Patch) +
			header.n_textures * sizeof(Texture);
}

uint32_t NexusData::nodeVertexCount(uint32_t node) const {
	if(header.version == 5)
		return nxs5_macronodes.at(node).nvert;
	return nodes[node].nvert;
}

uint32_t NexusData::nodeFaceCount(uint32_t node) const {
	if(header.version == 5)
		return nxs5_macronodes.at(node).nface;
	return nodes[node].nface;
}

void NexusData::initIndex() {
	nodes = new Node[header.n_nodes];
	patches = new Patch[header.n_patches];
	textures = new Texture[header.n_textures];

	nodedata = new NodeData[header.n_nodes];
	texturedata = new TextureData[header.n_textures];
}

void NexusData::loadIndex() {
	if(header.version == 5) {
		const uint64_t bytes = indexSize();
		if(bytes > std::numeric_limits<size_t>::max())
			throw std::runtime_error("NXS5 index is too large to load");
		std::vector<char> buffer(static_cast<size_t>(bytes));
		if(!file->seek(nxs5_index_offset) ||
		   file->read(buffer.data(), buffer.size()) != static_cast<long long>(buffer.size()))
			throw std::runtime_error("could not read NXS5 DAG tables");
		loadIndex(buffer.data());
		return;
	}

	initIndex();

	//fread(nodes, sizeof(Node), header.n_nodes, file);
	//fread(patches, sizeof(Patch), header.n_patches, file);
	//fread(textures, sizeof(Texture), header.n_textures, file);
	file->read((char *)nodes, sizeof(Node)*header.n_nodes);
	file->read((char *)patches, sizeof(Patch)*header.n_patches);
	file->read((char *)textures, sizeof(Texture)*header.n_textures);
	countRoots();
	loaded = true;
}

void NexusData::loadIndex(char *buffer) {
	initIndex();
	if(header.version == 5) {
		std::memset(nodes, 0, sizeof(Node) * header.n_nodes);
		nxs5_macronodes.resize(header.n_nodes);
		const char *cursor = buffer;
		for(uint32_t i = 0; i < header.n_nodes; ++i) {
			Macronode& record = nxs5_macronodes[i];
			record.offset = readU64(cursor);
			record.size = readU32(cursor);
			record.nvert = readU32(cursor);
			record.nface = readU32(cursor);
			record.error = readF32(cursor);
			const float x = readF32(cursor);
			const float y = readF32(cursor);
			const float z = readF32(cursor);
			const float radius = readF32(cursor);
			record.sphere = Sphere(Vector3f{x, y, z}, radius);
			record.tight_radius = readF32(cursor);
			record.first_macroedge = readU32(cursor);
			record.first_micronode = readU32(cursor);
			record.texture_width = readU32(cursor);
			record.texture_height = readU32(cursor);

			Node& node = nodes[i];
			node.nvert = static_cast<uint16_t>(std::min<uint32_t>(
				record.nvert, std::numeric_limits<uint16_t>::max()));
			node.nface = static_cast<uint16_t>(std::min<uint32_t>(
				record.nface, std::numeric_limits<uint16_t>::max()));
			node.error = record.error;
			node.sphere = record.sphere;
			node.tight_radius = record.tight_radius;
			node.first_patch = record.first_macroedge;
			if(record.first_macroedge > header.n_patches ||
			   (i && record.first_macroedge < nxs5_macronodes[i - 1].first_macroedge))
				throw std::runtime_error("invalid NXS5 macronode edge range");
			if(i < header.n_nodes - 1 && record.size == 0)
				throw std::runtime_error("NXS5 macronode has an empty payload");
			if(header.n_textures && i < header.n_nodes - 1) {
				if(record.texture_width > static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
				   record.texture_height > static_cast<uint32_t>(std::numeric_limits<int>::max()))
					throw std::runtime_error("NXS5 texture dimensions are too large");
				texturedata[i].width = record.texture_width;
				texturedata[i].height = record.texture_height;
				textures[i].matrix[0] = 1.0f;
				textures[i].matrix[5] = 1.0f;
				textures[i].matrix[10] = 1.0f;
				textures[i].matrix[15] = 1.0f;
			}
		}
		if(!header.n_nodes ||
		   nxs5_macronodes.back().first_macroedge != header.n_patches)
			throw std::runtime_error("invalid NXS5 macronode sentinel");

		for(uint32_t i = 0; i < header.n_patches; ++i) {
			const uint32_t target = readU32(cursor);
			const uint32_t triangle_end = readU32(cursor);
			const uint32_t source_node = static_cast<uint32_t>(
				std::upper_bound(nxs5_macronodes.begin(), nxs5_macronodes.end(),
								 i, [](uint32_t edge, const Macronode& record) {
									 return edge < record.first_macroedge;
								 }) - nxs5_macronodes.begin() - 1);
			if(target != std::numeric_limits<uint32_t>::max() &&
			   target >= header.n_nodes - 1)
				throw std::runtime_error("NXS5 edge references an invalid macronode");
			patches[i].node = target == std::numeric_limits<uint32_t>::max()
				? header.n_nodes - 1 : target;
			patches[i].triangle_offset = triangle_end;
			patches[i].texture = header.n_textures ? source_node : 0xffffffff;
		}

		float min_x = std::numeric_limits<float>::max();
		float min_y = std::numeric_limits<float>::max();
		float min_z = std::numeric_limits<float>::max();
		float max_x = std::numeric_limits<float>::lowest();
		float max_y = std::numeric_limits<float>::lowest();
		float max_z = std::numeric_limits<float>::lowest();
		for(uint32_t i = 0; i + 1 < header.n_nodes; ++i) {
			const Sphere& sphere = nxs5_macronodes[i].sphere;
			min_x = std::min(min_x, sphere.Center().x - sphere.Radius());
			min_y = std::min(min_y, sphere.Center().y - sphere.Radius());
			min_z = std::min(min_z, sphere.Center().z - sphere.Radius());
			max_x = std::max(max_x, sphere.Center().x + sphere.Radius());
			max_y = std::max(max_y, sphere.Center().y + sphere.Radius());
			max_z = std::max(max_z, sphere.Center().z + sphere.Radius());
		}
		if(header.n_nodes > 1) {
			const Vector3f center{(min_x + max_x) * 0.5f,
								 (min_y + max_y) * 0.5f,
								 (min_z + max_z) * 0.5f};
			float radius = 0.0f;
			for(uint32_t i = 0; i + 1 < header.n_nodes; ++i) {
				const Sphere& sphere = nxs5_macronodes[i].sphere;
				const float dx = center.x - sphere.Center().x;
				const float dy = center.y - sphere.Center().y;
				const float dz = center.z - sphere.Center().z;
				radius = std::max(radius, std::sqrt(dx * dx + dy * dy + dz * dz) +
										 sphere.Radius());
			}
			header.sphere = Sphere(center, radius);
		}
		countRoots();
		loaded = true;
		return;
	}

	uint32_t size = sizeof(Node)*header.n_nodes;
	memcpy(nodes, buffer, size);
	buffer += size;

	size = sizeof(Patch)*header.n_patches;
	memcpy(patches, buffer, size);
	buffer += size;

	size = sizeof(Texture)*header.n_textures;
	memcpy(textures, buffer, size);

	countRoots();
	loaded = true;
}

uint32_t NexusData::size(uint32_t node) {
	if(header.version == 5)
		return nxs5_macronodes.at(node).size;
	return nodes[node].getSize();
}

uint64_t NexusData::loadNxs5Node(
	uint32_t n, const std::function<void(uint64_t, char *, size_t)>& read) {
	if(header.version != 5 || n + 1 >= header.n_nodes)
		throw std::runtime_error("invalid NXS5 macronode index");
	const Macronode& record = nxs5_macronodes[n];
	if(record.size < 8 || !read)
		throw std::runtime_error("invalid NXS5 macronode payload size");

	auto read_at = [&](size_t relative_offset, char *destination, size_t count) {
		if(relative_offset > record.size || count > record.size - relative_offset ||
		   record.offset > std::numeric_limits<uint64_t>::max() - relative_offset)
			throw std::runtime_error("NXS5 macronode payload range is out of bounds");
		read(record.offset + relative_offset, destination, count);
	};

	char size_buffer[4];
	read_at(0, size_buffer, sizeof(size_buffer));
	const char *size_cursor = size_buffer;
	const size_t geometry_size = readU32(size_cursor);
	const size_t vertex_count = nodeVertexCount(n);
	const size_t face_count = nodeFaceCount(n);
	const size_t vertex_stride = header.signature.vertex.vertexSize();
	const size_t face_stride = header.signature.face.size();
	const size_t max_size = std::numeric_limits<size_t>::max();
	if((vertex_stride && vertex_count > max_size / vertex_stride) ||
	   (face_stride && face_count > (max_size - vertex_count * vertex_stride) / face_stride))
		throw std::runtime_error("NXS5 geometry is too large to load");
	const size_t vertex_size = vertex_count * vertex_stride;
	const size_t face_size = face_count * face_stride;
	const size_t expected_geometry_size = vertex_size + face_size;
	const bool geometry_compressed = nxs5_geometry_compressed;
	if(geometry_size > record.size - 8 ||
	   (!geometry_compressed && geometry_size != expected_geometry_size))
		throw std::runtime_error("invalid NXS5 geometry size");

	std::vector<char> geometry(geometry_size);
	read_at(4, geometry.data(), geometry.size());
	if(geometry_compressed) {
		if(geometry.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
			throw std::runtime_error("NXS5 compressed geometry is too large to decode");

		crt::Decoder decoder(static_cast<int>(geometry.size()),
			reinterpret_cast<const unsigned char *>(geometry.data()));
		if(decoder.nvert != nodeVertexCount(n) ||
		   decoder.nface != nodeFaceCount(n))
			throw std::runtime_error("NXS5 compressed geometry counts do not match its index");

		std::vector<char> decoded(expected_geometry_size, 0);
		std::vector<std::uint16_t> indices(face_count * 3);
		PlanarVertexData planar(header.signature.vertex, nodeVertexCount(n));
		if(!decoder.setPositions(reinterpret_cast<float *>(
				planar.component(VertexElement::COORD))))
			throw std::runtime_error("NXS5 compressed geometry has no positions");
		if(header.signature.vertex.hasNormals() &&
		   !decoder.setNormals(reinterpret_cast<std::int16_t *>(
				planar.component(VertexElement::NORM))))
			throw std::runtime_error("NXS5 compressed geometry has no normals");
		if(header.signature.vertex.hasColors() &&
		   !decoder.setColors(reinterpret_cast<unsigned char *>(
				planar.component(VertexElement::COLOR))))
			throw std::runtime_error("NXS5 compressed geometry has no colors");
		if(header.signature.vertex.hasTextures() &&
		   !decoder.setUvs(reinterpret_cast<float *>(
				planar.component(VertexElement::TEX))))
			throw std::runtime_error("NXS5 compressed geometry has no texture coordinates");
		if(nodeFaceCount(n))
			decoder.setIndex(indices.data());
		decoder.decode();
		planar.interleave(decoded.data());
		if(face_size)
			std::memcpy(decoded.data() + vertex_size, indices.data(),
						static_cast<size_t>(face_size));
		geometry.swap(decoded);
	}
	read_at(4 + geometry_size, size_buffer, sizeof(size_buffer));
	size_cursor = size_buffer;
	const uint32_t dag_size = readU32(size_cursor);
	if(dag_size > record.size - 8 - geometry_size)
		throw std::runtime_error("invalid NXS5 micronode DAG size");

	std::vector<char> base_color_data;
	size_t relative_texture_offset = 8 + geometry_size + dag_size;
	// Texture slots are serialized in the order declared by the JSON header. The
	// selected base-color slot is enough for the current viewer.
	for(uint32_t slot = 0; slot < nxs5_texture_slot_count; ++slot) {
		if(relative_texture_offset > record.size ||
		   record.size - relative_texture_offset < sizeof(size_buffer))
			throw std::runtime_error("truncated NXS5 texture size");
		read_at(relative_texture_offset, size_buffer, sizeof(size_buffer));
		size_cursor = size_buffer;
		const uint32_t encoded_size = readU32(size_cursor);
		relative_texture_offset += sizeof(size_buffer);
		if(encoded_size > record.size - relative_texture_offset)
			throw std::runtime_error("truncated NXS5 texture data");
		if(static_cast<int>(slot) == nxs5_base_color_slot) {
			base_color_data.resize(encoded_size);
			read_at(relative_texture_offset, base_color_data.data(), base_color_data.size());
		}
		relative_texture_offset += encoded_size;
	}

	if(relative_texture_offset != record.size)
		throw std::runtime_error("NXS5 texture slot count does not match the payload");

	NodeData& node_data = nodedata[n];
	if(node_data.memory)
		throw std::runtime_error("NXS5 macronode is already loaded");
	node_data.memory = new char[expected_geometry_size];
	std::memcpy(node_data.memory, geometry.data(), expected_geometry_size);
	node_data.memory_owned = true;

	uint64_t memory_size = expected_geometry_size;
	Node& node = nodes[n];
	for(uint32_t p = node.first_patch; p < node.last_patch(); ++p) {
		const uint32_t texture_index = patches[p].texture;
		if(texture_index == 0xffffffff)
			continue;
		TextureData& data = texturedata[texture_index];
		std::lock_guard<std::mutex> texture_locker(data.mutex);
		++data.count_ram;
		if(data.count_ram > 1)
			continue;
		if(base_color_data.empty())
			throw std::runtime_error("NXS5 base-color texture is missing");
		data.memory = new char[base_color_data.size()];
		std::memcpy(data.memory, base_color_data.data(), base_color_data.size());
		data.memory_owned = true;
		data.encoded_size = static_cast<uint32_t>(base_color_data.size());
		loadImageFromData(data, texture_index);
		memory_size += static_cast<uint64_t>(data.width) * data.height * 4;
	}
	return memory_size;
}


uint64_t NexusData::loadRam(uint32_t n) {
	if(header.version == 5) {
		if(n + 1 >= header.n_nodes)
			throw std::runtime_error("invalid NXS5 macronode index");
		return loadNxs5Node(n, [this](uint64_t offset, char *destination, size_t count) {
			std::lock_guard<std::mutex> file_locker(file_mutex);
			if(!file->seek(offset) ||
			   file->read(destination, count) != static_cast<long long>(count))
				throw std::runtime_error("could not read NXS5 macronode payload");
		});
	}

	Signature &sign = header.signature;
	if(sign.flags & Signature::MECO)
		throw "MECO-compressed Nexus files are no longer supported";
	Node &node = nodes[n];
	uint64_t offset = node.getBeginOffset();

	NodeData &d = nodedata[n];
	uint64_t compressed_size = node.getEndOffset() - offset;

	const uint64_t interleaved_vertex_size =
		static_cast<uint64_t>(node.nvert) * sign.vertex.vertexSize();
	const uint64_t planar_vertex_size =
		static_cast<uint64_t>(node.nvert) * sign.vertex.size();
	const uint64_t face_size = static_cast<uint64_t>(node.nface) * sign.face.size();
	uint64_t size = interleaved_vertex_size + face_size;
	const uint64_t source_size =
		(sign.isInterleaved() ? interleaved_vertex_size : planar_vertex_size) + face_size;



	if(!sign.isCompressed()) {
		char *source;
		if(sign.isDeepzoom()) {
			std::lock_guard<std::mutex> file_locker(file_mutex);
			source = file->loadDZNode(n);
		} else {
			std::lock_guard<std::mutex> file_locker(file_mutex);
			source = (char *)file->map(offset, source_size);
		}
		if(!source)
			throw std::runtime_error("could not load node data");

		if(sign.isInterleaved()) {
			d.memory = source;
			d.memory_owned = false;
		} else {
			PlanarVertexData planar(sign.vertex, node.nvert);
			planar.readPlanar(source);
			d.memory = new char[size]{};
			d.memory_owned = true;
			planar.interleave(d.memory);
			if(face_size)
				memcpy(d.memory + interleaved_vertex_size, source + planar_vertex_size, face_size);

			std::lock_guard<std::mutex> file_locker(file_mutex);
			if(sign.isDeepzoom())
				file->dropDZNode(source);
			else
				file->unmap((unsigned char *)source);
		}

	} else {

		char *buffer = nullptr;
		if(sign.isDeepzoom()) {
			std::lock_guard<std::mutex> file_locker(file_mutex);
			buffer = file->loadDZNode(n);
		} else {
			buffer = new char[compressed_size];
			std::lock_guard<std::mutex> file_locker(file_mutex);
			file->seek(offset);
			int64_t r = file->read(buffer, compressed_size);
			assert(r == (int64_t)compressed_size);
		}

		d.memory = new char[size]{};
		d.memory_owned = true;

		if(sign.flags & Signature::CORTO) {
			PlanarVertexData planar(sign.vertex, node.nvert);

			crt::Decoder decoder(compressed_size, (unsigned char *)buffer);

			decoder.setPositions(reinterpret_cast<float *>(planar.component(VertexElement::COORD)));
			if(sign.vertex.hasNormals())
				decoder.setNormals(reinterpret_cast<int16_t *>(planar.component(VertexElement::NORM)));
			if(sign.vertex.hasColors())
				decoder.setColors(reinterpret_cast<unsigned char *>(planar.component(VertexElement::COLOR)));
			if(sign.vertex.hasTextures())
				decoder.setUvs(reinterpret_cast<float *>(planar.component(VertexElement::TEX)));
			if(node.nface)
				decoder.setIndex(d.faces(sign, node.nvert));

			decoder.decode();

			//Shuffle every attribute with the point order used by CORTO.
			if(!sign.face.hasIndex()) {
				std::vector<int> order(node.nvert);
				for(int i = 0; i < node.nvert; i++)
					order[i] = i;

				unsigned seed = 0;
				std::shuffle(order.begin(), order.end(), std::default_random_engine(seed));

				for(unsigned int c = 0; c < VertexElement::COMPONENT_COUNT; ++c) {
					const std::size_t bytes = sign.vertex.attributes[c].size();
					if(!bytes)
						continue;
					std::vector<char> shuffled(static_cast<std::size_t>(node.nvert) * bytes);
					char *component = planar.component(c);
					for(uint32_t i = 0; i < node.nvert; ++i)
						memcpy(shuffled.data() + static_cast<std::size_t>(i) * bytes,
						       component + static_cast<std::size_t>(order[i]) * bytes,
						       bytes);
					memcpy(component, shuffled.data(), shuffled.size());
				}
			}

			planar.interleave(d.memory);
		}
		if(sign.isDeepzoom()) {
			std::lock_guard<std::mutex> file_locker(file_mutex);
			file->dropDZNode(buffer);
		} else {
			delete []buffer;
		}
	}

	assert(d.memory);
	// If DEEPZOOM mode, textures are stored externally (in _files/) — skip texture loading here.
	if(header.n_textures) {
		//be sure to load images
		for(uint32_t p = node.first_patch; p < node.last_patch(); p++) {
			uint32_t t = patches[p].texture;
			if(t == 0xffffffff) continue;

			TextureData &data = texturedata[t];
			std::lock_guard<std::mutex> texture_locker(data.mutex);
			data.count_ram++;
			if(data.count_ram > 1)
				continue;

			Texture &texture = textures[t];
			if(sign.isDeepzoom()) {
				std::lock_guard<std::mutex> file_locker(file_mutex);
				data.memory = file->loadDZTex(n);
			} else {
				std::lock_guard<std::mutex> file_locker(file_mutex);
				data.memory = (char *)file->map(texture.getBeginOffset(), texture.getSize());
			}
			data.memory_owned = false;
			if(!data.memory) {
				cerr << "Failed mapping texture data" << endl;
				exit(0);
			}

			loadImageFromData(data, t);

			/*
			QImage img;
			bool success = img.loadFromData((uchar *)data.memory, texture.getSize());
			file->unmap((uchar *)data.memory);

			if(!success) {
				cerr << "Failed loading texture" << endl;
				exit(0);
			}

			img = img.convertToFormat(QImage::Format_RGBA8888);
			data.width = img.width();
			data.height = img.height();

			int imgsize = data.width*data.height*4;
			data.memory = new char[imgsize];
			data.memory_owned = true;

			//flip memory for texture
			int linesize = img.width()*4;
			char *mem = data.memory + linesize*(img.height()-1);
			for(int i = 0; i < img.height(); i++) {
				memcpy(mem, img.scanLine(i), linesize);
				mem -= linesize;
			}
			*/
			int imgsize = data.width * data.height * 4;
			size += imgsize;
		}
	}
	return size;
}

uint64_t NexusData::dropRam(uint32_t n, bool write) {
	Node &node = nodes[n];
	NodeData &data = nodedata[n];

	assert(!write);
	assert(!data.vbo);
	assert(data.memory);

	auto &sign = header.signature;
	if(data.memory_owned) {
		delete []data.memory;
	} else if(sign.isDeepzoom()) {
		std::lock_guard<std::mutex> file_locker(file_mutex);
		file->dropDZNode(data.memory);
	} else {
		std::lock_guard<std::mutex> file_locker(file_mutex);
		file->unmap((unsigned char *)data.memory);
	}

	data.memory = NULL;
	data.memory_owned = false;

	//report RAM size for compressed meshes.
	uint64_t size = static_cast<uint64_t>(nodeVertexCount(n)) * sign.vertex.vertexSize() +
				nodeFaceCount(n) * sign.face.size();

	if(header.n_textures) {
		for(uint32_t p = node.first_patch; p < node.last_patch(); p++) {
			uint32_t t = patches[p].texture;
			if(t == 0xffffffff) continue;

			TextureData &tdata = texturedata[t];
			std::lock_guard<std::mutex> texture_locker(tdata.mutex);
			tdata.count_ram--;
			if(tdata.count_ram != 0) continue;
			if(!tdata.memory) {
				tdata.memory_owned = false;
				tdata.encoded_size = 0;
			} else if(tdata.memory_owned) {
				delete []tdata.memory;
			} else if(sign.isDeepzoom()) {
				std::lock_guard<std::mutex> file_locker(file_mutex);
				file->dropDZTex(tdata.memory);
			} else {
				std::lock_guard<std::mutex> file_locker(file_mutex);
				file->unmap((unsigned char *)tdata.memory);
			}

			tdata.memory = NULL;
			tdata.memory_owned = false;
			tdata.encoded_size = 0;
			size += tdata.width*tdata.height*4;
		}
	}
	return size;
}


//local structure for keeping track of nodes and their distance
class DNode {
public:
	uint32_t node;
	float dist;
	DNode(uint32_t n = 0, float d = 0.0f): node(n), dist(d) {}
	bool operator<(const DNode &n) const {
		return dist < n.dist;
	}
};

bool closest(const nx::Sphere &sphere, const nx::Ray3 &ray, float &distance) {
	if(sphere.Radius() < 0) return false;
	nx::Vector3f offset = ray.Origin() - sphere.Center();
	const nx::Vector3f &direction = ray.Direction();
	float b = offset.dot(direction);
	float c = offset.squaredNorm() - sphere.Radius()*sphere.Radius();
	float discriminant = b*b - c; // direction is normalized
	if(discriminant < 0) return false;
	float root = std::sqrt(discriminant);
	float near_distance = -b - root;
	float far_distance = -b + root;
	if(far_distance < 0) return false;
	distance = near_distance < 0 ? 0.0f : near_distance;
	return true;
}

bool NexusData::intersects(nx::Ray3 &ray, float &distance) {
	uint32_t sink = header.n_nodes -1;

	if(!ray.NormalizeDirection()) return false;

	if(!closest(header.sphere, ray, distance))
		return false;

	distance = 1e20f;

	//keep track of visited nodes (it is a DAG not a tree!
	std::vector<bool> visited(header.n_nodes, false);
	std::vector<DNode> candidates;      //heap of nodes
	candidates.push_back(DNode(0, distance));

	bool hit = false;

	while(candidates.size()) {
		pop_heap(candidates.begin(), candidates.end());
		DNode candidate = candidates.back();
		candidates.pop_back();

		if(candidate.dist > distance) break;

		Node &node = nodes[candidate.node];

		if(node.first_patch  == sink) {
			if(candidate.dist < distance) {
				distance = candidate.dist;
				hit = true;
			}
			continue;
		}

		//not a leaf, insert children (if they intersect
		for(uint32_t i = node.first_patch; i < node.last_patch(); i++) {
			uint32_t child = patches[i].node;
			if(child == sink) continue;
			if(visited[child]) continue;

			float d;
			if(closest(nodes[child].sphere, ray, d)) {
				candidates.push_back(DNode(child, d));
				push_heap(candidates.begin(), candidates.end());
				visited[child] = true;
			}
		}
	}
	distance = sqrt(distance);
	return hit;
}
