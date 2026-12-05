#include "export_nxs.h"
#include "build_parameters.h"
#include "geometry_compression.h"
#include "mesh_hierarchy.h"
#include "../src/core/json.hpp"
#include "../src/core/material.h"
#include "../src/core/mappedmesh.h"

#include <QBuffer>
#include <QByteArray>
#include <QImage>
#include <QImageWriter>
#include <QIODevice>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <unordered_map>

namespace nx {
namespace {

using Json = nlohmann::json;

constexpr std::uint32_t MacronodeRecordSize = 60;
constexpr std::uint32_t MacroEdgeRecordSize = 8;
constexpr std::uint32_t MicroNodeRecordSize = 24;
constexpr std::uint32_t MicroEdgeRecordSize = 12;

struct OrderedCluster {
	Index cluster_id;
	Index micronode_id;
	std::uint32_t macro_target;
};

struct MicroEdge {
	std::uint32_t node;
	std::uint32_t first_triangle;
	std::uint32_t triangle_end;
};

struct Geometry {
	std::uint32_t vertex_count = 0;
	std::uint32_t triangle_count = 0;
	std::vector<std::uint8_t> bytes;
};

void appendU16(std::vector<std::uint8_t>& out, std::uint16_t value) {
	out.push_back(static_cast<std::uint8_t>(value));
	out.push_back(static_cast<std::uint8_t>(value >> 8));
}

void appendU32(std::vector<std::uint8_t>& out, std::uint32_t value) {
	for (int i = 0; i < 4; ++i)
		out.push_back(static_cast<std::uint8_t>(value >> (i * 8)));
}

void appendU64(std::vector<std::uint8_t>& out, std::uint64_t value) {
	for (int i = 0; i < 8; ++i)
		out.push_back(static_cast<std::uint8_t>(value >> (i * 8)));
}

void appendF32(std::vector<std::uint8_t>& out, float value) {
	static_assert(sizeof(float) == sizeof(std::uint32_t));
	appendU32(out, std::bit_cast<std::uint32_t>(value));
}

void writeU16At(std::vector<std::uint8_t>& out, std::size_t offset, std::uint16_t value) {
	if (offset > out.size() || out.size() - offset < 2)
		throw std::runtime_error("NXS5: vertex attribute offset is out of range");
	out[offset] = static_cast<std::uint8_t>(value);
	out[offset + 1] = static_cast<std::uint8_t>(value >> 8);
}

void writeU32At(std::vector<std::uint8_t>& out, std::size_t offset, std::uint32_t value) {
	if (offset > out.size() || out.size() - offset < 4)
		throw std::runtime_error("NXS5: vertex attribute offset is out of range");
	for (int i = 0; i < 4; ++i)
		out[offset + i] = static_cast<std::uint8_t>(value >> (i * 8));
}

void writeF32At(std::vector<std::uint8_t>& out, std::size_t offset, float value) {
	writeU32At(out, offset, std::bit_cast<std::uint32_t>(value));
}

void appendSphere(std::vector<std::uint8_t>& out, const Sphere& sphere) {
	appendF32(out, sphere.Center().x);
	appendF32(out, sphere.Center().y);
	appendF32(out, sphere.Center().z);
	appendF32(out, sphere.Radius());
}


std::int16_t encodeNormal(float value) {
	const float scaled = std::clamp(value, -1.0f, 1.0f) * 32767.0f;
	return static_cast<std::int16_t>(std::lround(scaled));
}

Geometry buildGeometry(const MappedMesh& mesh,
					   const std::vector<Index>& cluster_ids,
					   const Signature& signature,
					   const BuildParameters& parameters) {
	if (cluster_ids.empty())
		throw std::runtime_error("NXS5: cannot serialize geometry without clusters");

	Geometry geometry;
	geometry.triangle_count = 0;
	std::vector<std::uint32_t> group_ends;
	group_ends.reserve(cluster_ids.size());
	for (Index cluster_id : cluster_ids) {
		const Cluster& cluster = mesh.clusters[cluster_id];
		geometry.triangle_count += cluster.triangle_count;
		group_ends.push_back(static_cast<std::uint32_t>(geometry.triangle_count));
	}

	std::vector<Index> source_wedges;
	std::unordered_map<Index, std::uint16_t> local_wedges;
	local_wedges.reserve(geometry.triangle_count * 3 / 2);
	std::vector<std::uint16_t> indices;
	indices.reserve(geometry.triangle_count * 3);

	for (Index cluster_id : cluster_ids) {
		const Cluster& cluster = mesh.clusters[cluster_id];
		const std::size_t end = static_cast<std::size_t>(cluster.triangle_offset) +
								cluster.triangle_count;
		for (std::size_t triangle_id = cluster.triangle_offset; triangle_id < end; ++triangle_id) {
			const Triangle& triangle = mesh.triangles[triangle_id];
			for (int corner = 0; corner < 3; ++corner) {
				const Index wedge_id = triangle.w[corner];
				auto it = local_wedges.find(wedge_id);
				if (it == local_wedges.end()) {
					if (source_wedges.size() > std::numeric_limits<std::uint16_t>::max())
						throw std::runtime_error("NXS5: geometry exceeds 16-bit index range");
					const auto local_index = static_cast<std::uint16_t>(source_wedges.size());
					source_wedges.push_back(wedge_id);
					it = local_wedges.emplace(wedge_id, local_index).first;
				}
				indices.push_back(it->second);
			}
		}
	}

	geometry.vertex_count = source_wedges.size();
	const std::size_t stride = signature.vertex.vertexSize();
	const std::size_t vertex_bytes = source_wedges.size() * stride;
	std::vector<std::uint8_t> vertices(vertex_bytes, 0);

	for (std::size_t i = 0; i < source_wedges.size(); ++i) {
		const Wedge& wedge = mesh.wedges[source_wedges[i]];
		if (wedge.p >= mesh.positions.size())
			throw std::runtime_error("NXS5: wedge references an invalid position");
		const std::size_t base = i * stride;
		const Vector3f& position = mesh.positions[wedge.p];
		const std::size_t position_offset =
			base + signature.vertex.componentOffset(VertexElement::COORD);
		writeF32At(vertices, position_offset, position.x);
		writeF32At(vertices, position_offset + 4, position.y);
		writeF32At(vertices, position_offset + 8, position.z);

		if (signature.vertex.hasNormals() && wedge.n != NONE && wedge.n < mesh.normals.size()) {
			const Vector3f& normal = mesh.normals[wedge.n];
			const std::size_t normal_offset =
				base + signature.vertex.componentOffset(VertexElement::NORM);
			writeU16At(vertices, normal_offset,
					   static_cast<std::uint16_t>(encodeNormal(normal.x)));
			writeU16At(vertices, normal_offset + 2,
					   static_cast<std::uint16_t>(encodeNormal(normal.y)));
			writeU16At(vertices, normal_offset + 4,
					   static_cast<std::uint16_t>(encodeNormal(normal.z)));
		}

		if (signature.vertex.hasColors()) {
			if (!mesh.colors.empty()) {
				if (wedge.p >= mesh.colors.size())
					throw std::runtime_error("NXS5: color attribute is missing for a position");
				const Rgba8& color = mesh.colors[wedge.p];
				const std::size_t color_offset =
					base + signature.vertex.componentOffset(VertexElement::COLOR);
				vertices[color_offset] = color.r;
				vertices[color_offset + 1] = color.g;
				vertices[color_offset + 2] = color.b;
				vertices[color_offset + 3] = color.a;
			}
		}

		if (signature.vertex.hasTextures()) {
			if (wedge.t == NONE || wedge.t >= mesh.texcoords.size())
				throw std::runtime_error("NXS5: texture coordinate is missing for a wedge");
			const Vector2f& texcoord = mesh.texcoords[wedge.t];
			const std::size_t texcoord_offset =
				base + signature.vertex.componentOffset(VertexElement::TEX);
			writeF32At(vertices, texcoord_offset, texcoord.u);
			writeF32At(vertices, texcoord_offset + 4, texcoord.v);
		}
	}

	geometry.bytes.reserve(vertex_bytes + indices.size() * sizeof(std::uint16_t));
	geometry.bytes.insert(geometry.bytes.end(), vertices.begin(), vertices.end());
	for (std::uint16_t index : indices)
		appendU16(geometry.bytes, index);
	if (parameters.compress_geometry) {
		std::vector<float> position_values;
		position_values.reserve(source_wedges.size() * 3);
		std::vector<std::int16_t> normal_values;
		std::vector<std::uint8_t> color_values;
		std::vector<float> texcoord_values;
		if (signature.vertex.hasNormals())
			normal_values.reserve(source_wedges.size() * 3);
		if (signature.vertex.hasColors())
			color_values.reserve(source_wedges.size() * 4);
		if (signature.vertex.hasTextures())
			texcoord_values.reserve(source_wedges.size() * 2);

		for (Index wedge_id : source_wedges) {
			const Wedge& wedge = mesh.wedges[wedge_id];
			const Vector3f& position = mesh.positions[wedge.p];
			position_values.push_back(position.x);
			position_values.push_back(position.y);
			position_values.push_back(position.z);

			if (signature.vertex.hasNormals()) {
				Vector3f normal{0, 0, 0};
				if (mesh.has_normals && wedge.n != NONE && wedge.n < mesh.normals.size())
					normal = mesh.normals[wedge.n];
				normal_values.push_back(encodeNormal(normal.x));
				normal_values.push_back(encodeNormal(normal.y));
				normal_values.push_back(encodeNormal(normal.z));
			}

			if (signature.vertex.hasColors()) {
				Rgba8 color{0, 0, 0, 0};
				if (!mesh.colors.empty())
					color = mesh.colors[wedge.p];
				color_values.push_back(color.r);
				color_values.push_back(color.g);
				color_values.push_back(color.b);
				color_values.push_back(color.a);
			}

			if (signature.vertex.hasTextures()) {
				const Vector2f& texcoord = mesh.texcoords[wedge.t];
				texcoord_values.push_back(texcoord.u);
				texcoord_values.push_back(texcoord.v);
			}
		}

		EncodedGeometry encoded = encodeCortoGeometry(
			position_values.data(),
			normal_values.empty() ? nullptr : normal_values.data(),
			color_values.empty() ? nullptr : color_values.data(),
			texcoord_values.empty() ? nullptr : texcoord_values.data(),
			indices, geometry.vertex_count, geometry.triangle_count,
            parameters, group_ends);
		geometry.bytes = std::move(encoded.bytes);
		geometry.vertex_count = encoded.vertex_count;
		geometry.triangle_count = encoded.triangle_count;
	}
	return geometry;
}

template<typename ParentResolver>
std::vector<Patch> buildEdges(const MappedMesh& mesh,
							  const std::vector<Index>& cluster_ids,
							  std::size_t level,
							  ParentResolver resolve_parent,
							  std::uint64_t triangle_offset_start = 0) {
	std::vector<Patch> edges;
	std::uint64_t triangle_end = triangle_offset_start;
	for (Index cluster_id : cluster_ids) {
		if (cluster_id >= mesh.clusters.size())
			throw std::runtime_error("NXS5: cluster index is out of range");
		const Cluster& cluster = mesh.clusters[cluster_id];
		std::uint32_t target = NONE;
		if (cluster.node == NONE) {
			if (level != 0)
				throw std::runtime_error("NXS5: non-base cluster has no parent micronode");
		} else {
			if (level == 0)
				throw std::runtime_error("NXS5: base-level cluster unexpectedly has a parent");
			target = resolve_parent(cluster.node);
			if (target == NONE)
				throw std::runtime_error("NXS5: parent node mapping is invalid");
		}

		triangle_end += cluster.triangle_count;
		if (!edges.empty() && edges.back().node == target) {
			edges.back().triangle_offset = static_cast<std::uint32_t>(triangle_end);
		} else {
			edges.push_back({target, static_cast<std::uint32_t>(triangle_end), NONE});
		}
	}
	return edges;
}

std::vector<std::vector<MicroEdge>> buildMicroEdges(
	const MappedMesh& mesh,
	const std::vector<OrderedCluster>& ordered_clusters,
	const std::vector<Index>& ordered_micronode_ids,
	std::size_t level,
	const std::vector<std::vector<std::uint32_t>>& level_micro_to_global,
	std::uint32_t first_micronode) {
	std::vector<std::vector<MicroEdge>> edges(ordered_micronode_ids.size());
	std::uint64_t triangle_offset = 0;
	for (const OrderedCluster& ordered_cluster : ordered_clusters) {
		if (ordered_cluster.cluster_id >= mesh.clusters.size() ||
			ordered_cluster.micronode_id >= level_micro_to_global[level].size())
			throw std::runtime_error("NXS5: invalid ordered micronode cluster");
		const Cluster& cluster = mesh.clusters[ordered_cluster.cluster_id];
		const std::uint32_t source_global =
			level_micro_to_global[level][ordered_cluster.micronode_id];
		if (source_global < first_micronode ||
			source_global - first_micronode >= edges.size())
			throw std::runtime_error("NXS5: cluster micronode is outside its macronode");
		const std::size_t source_local = source_global - first_micronode;

		std::uint32_t target = NONE;
		if (cluster.node == NONE) {
			if (level != 0)
				throw std::runtime_error("NXS5: non-base cluster has no parent micronode");
		} else {
			if (level == 0)
				throw std::runtime_error("NXS5: base-level cluster unexpectedly has a parent");
			const std::size_t parent_level = level - 1;
			if (cluster.node >= level_micro_to_global[parent_level].size())
				throw std::runtime_error("NXS5: microedge parent micronode is out of range");
			target = level_micro_to_global[parent_level][cluster.node];
			if (target == NONE)
				throw std::runtime_error("NXS5: microedge parent micronode has no serialized ID");
		}

		const std::uint64_t triangle_start = triangle_offset;
		triangle_offset += cluster.triangle_count;
		if (triangle_offset > std::numeric_limits<std::uint32_t>::max())
			throw std::runtime_error("NXS5: macronode triangle range exceeds 32 bits");
		const std::uint32_t start = static_cast<std::uint32_t>(triangle_start);
		const std::uint32_t end = static_cast<std::uint32_t>(triangle_offset);
		std::vector<MicroEdge>& source_edges = edges[source_local];
		if (!source_edges.empty() && source_edges.back().node == target &&
			source_edges.back().triangle_end == start) {
			source_edges.back().triangle_end = end;
		} else {
			source_edges.push_back({target, start, end});
		}
	}
	return edges;
}

const char* textureSlotName(Material::TextureSlot slot) {
	switch (slot) {
	case Material::TextureSlot::BaseColor: return "base_color";
	case Material::TextureSlot::MetallicRoughness: return "metallic_roughness";
	case Material::TextureSlot::Specular: return "specular";
	case Material::TextureSlot::Normal: return "normal";
	case Material::TextureSlot::Occlusion: return "occlusion";
	case Material::TextureSlot::Emissive: return "emissive";
	case Material::TextureSlot::Count: break;
	}
	throw std::runtime_error("NXS5: invalid material texture slot");
}

Json materialToJson(const Material& material) {
	Json j;
	j["name"] = material.name;
	j["type"] = material.is_pbr() ? "pbr" : "phong";
	j["base_color_factor"] = {
		material.base_color[0], material.base_color[1],
		material.base_color[2], material.base_color[3]
	};
	j["base_color_texture"] = material.base_color_texture;
	j["metallic_factor"] = material.metallic_factor;
	j["roughness_factor"] = material.roughness_factor;
	j["metallic_roughness_texture"] = material.metallic_roughness_texture;
	j["specular_factor"] = {
		material.specular[0], material.specular[1], material.specular[2]
	};
	j["specular_texture"] = material.specular_texture;
	j["shininess"] = material.shininess;
	j["normal_texture"] = material.normal_texture;
	j["normal_scale"] = material.normal_scale;
	j["occlusion_texture"] = material.occlusion_texture;
	j["occlusion_strength"] = material.occlusion_strength;
	j["emissive_factor"] = {
		material.emissive_factor[0], material.emissive_factor[1], material.emissive_factor[2]
	};
	j["emissive_texture"] = material.emissive_texture;
	j["double_sided"] = material.double_sided;
	Json texture_ids = Json::array();
	for (Material::TextureId texture_id : material.texture_ids)
		texture_ids.push_back(texture_id);
	j["texture_ids"] = std::move(texture_ids);
	return j;
}

const char* attributeTypeName(std::uint8_t type) {
	switch (type) {
	case Attribute::BYTE: return "int8";
	case Attribute::UNSIGNED_BYTE: return "uint8";
	case Attribute::SHORT: return "int16";
	case Attribute::UNSIGNED_SHORT: return "uint16";
	case Attribute::INT: return "int32";
	case Attribute::UNSIGNED_INT: return "uint32";
	case Attribute::FLOAT: return "float32";
	case Attribute::DOUBLE: return "float64";
	default: return "none";
	}
}

Json signatureToJson(const Signature& signature) {
	static constexpr std::array<const char*, 8> vertex_names = {
		"position", "normal", "color", "texcoord", "data0", "data1", "data2", "data3"
	};
	static constexpr std::array<const char*, 8> face_names = {
		"index", "normal", "color", "texcoord", "data0", "data1", "data2", "data3"
	};
	Json vertex = Json::array();
	Json face = Json::array();
	for (std::size_t i = 0; i < 8; ++i) {
		const Attribute& attribute = signature.vertex.attributes[i];
		if (!attribute.isNull()) {
			vertex.push_back({
				{"name", vertex_names[i]},
				{"type", attributeTypeName(attribute.type)},
				{"components", attribute.number}
			});
		}
		const Attribute& face_attribute = signature.face.attributes[i];
		if (!face_attribute.isNull()) {
			face.push_back({
				{"name", face_names[i]},
				{"type", attributeTypeName(face_attribute.type)},
				{"components", face_attribute.number}
			});
		}
	}
	return Json{{"vertex", std::move(vertex)}, {"face", std::move(face)}};
}

struct TextureEncoding {
	QByteArray qt_format;
	const char* json_name = nullptr;
};

TextureEncoding getTextureEncoding(TextureFormat format) {
	switch (format) {
	case TextureFormat::JPEG: return {QByteArray("jpg"), "jpeg"};
	case TextureFormat::PNG: return {QByteArray("png"), "png"};
	case TextureFormat::WebP: return {QByteArray("webp"), "webp"};
	case TextureFormat::Basis:
	case TextureFormat::BC7:
	case TextureFormat::ASTC:
	case TextureFormat::ETC2:
		throw std::runtime_error("NXS5: requested texture format is not supported by the exporter");
	}
	throw std::runtime_error("NXS5: invalid texture format");
}

std::vector<std::uint8_t> encodeTexture(const MappedMesh& mesh,
									   std::uint32_t node_id,
									   std::size_t slot_index,
									   std::size_t slot_count,
									   const TextureEncoding& encoding,
									   int quality) {
	if (node_id >= mesh.node_textures.size())
		throw std::runtime_error("NXS5: texture node index is out of range");
	const NodeTexture& node_texture = mesh.node_textures[node_id];
	if (node_texture.width <= 0 || node_texture.height <= 0)
		throw std::runtime_error("NXS5: texture dimensions must be positive");
	if (node_texture.components != static_cast<int>(slot_count * 3))
		throw std::runtime_error("NXS5: texture component count does not match texture slots");

	const std::size_t pixel_count = node_texture.width * node_texture.height;
	const std::size_t slot_bytes = pixel_count * 3;
	const std::size_t total_bytes = slot_bytes * slot_count;
	if (node_texture.offset > mesh.texels.size() ||
		total_bytes > mesh.texels.size() - node_texture.offset)
		throw std::runtime_error("NXS5: texture data range is out of bounds");

	const std::uint8_t* source =
		mesh.texels.data() + node_texture.offset + slot_index * slot_bytes;
	QImage image(node_texture.width, node_texture.height, QImage::Format_RGB888);
	if (image.isNull())
		throw std::runtime_error("NXS5: could not allocate texture image");
	for (int y = 0; y < node_texture.height; ++y) {
		std::uint8_t* destination = image.scanLine(node_texture.height - y - 1);
		const std::size_t row_offset =
			static_cast<std::size_t>(y) * static_cast<std::size_t>(node_texture.width) * 3;
		std::memcpy(destination, source + row_offset,
					static_cast<std::size_t>(node_texture.width) * 3);
	}

	QByteArray encoded;
	QBuffer buffer(&encoded);
	if (!buffer.open(QIODevice::WriteOnly))
		throw std::runtime_error("NXS5: could not open texture encoder buffer");
	QImageWriter writer(&buffer, encoding.qt_format);
	writer.setQuality(quality);
	if (!writer.write(image))
		throw std::runtime_error("NXS5: texture encoding failed: " +
								 writer.errorString().toStdString());
	return std::vector<std::uint8_t>(encoded.constBegin(), encoded.constEnd());
}

void appendEdge(std::vector<std::uint8_t>& out, const Patch& edge) {
	appendU32(out, edge.node);
	appendU32(out, edge.triangle_offset);
}

void appendMacronode(std::vector<std::uint8_t>& out, const Macronode& record) {
	appendU64(out, record.offset);
	appendU32(out, record.size);
	appendU32(out, record.nvert);
	appendU32(out, record.nface);
	appendF32(out, record.error);
	appendSphere(out, record.sphere);
	appendF32(out, record.tight_radius);
	appendU32(out, record.first_macroedge);
	appendU32(out, record.first_micronode);
	appendU32(out, record.texture_width);
	appendU32(out, record.texture_height);
}

void writeBytes(std::ofstream& file, const std::vector<std::uint8_t>& bytes) {
	if (bytes.empty())
		return;
	file.write(reinterpret_cast<const char*>(bytes.data()),
			   static_cast<std::streamsize>(bytes.size()));
	if (!file)
		throw std::runtime_error("NXS5: file write failed");
}

std::uint64_t tellOffset(std::ofstream& file) {
	const std::streampos position = file.tellp();
	if (position == std::streampos(-1))
		throw std::runtime_error("NXS5: could not determine output offset");
	const std::streamoff offset = position;
	return static_cast<std::uint64_t>(offset);
}

std::vector<std::uint8_t> buildMacroPayload(
	const MappedMesh& mesh,
	const MacroNode& source,
	const std::vector<Index>& ordered_micronode_ids,
	const std::vector<OrderedCluster>& ordered_clusters,
	std::size_t macro_id,
	std::size_t level,
	const std::vector<std::vector<std::uint32_t>>& level_micro_to_global,
	const Signature& signature,
	const std::vector<Material::TextureSlot>& texture_slots,
	const TextureEncoding* texture_encoding,
	int texture_quality,
	const BuildParameters& parameters,
	Macronode& record) {

	std::vector<Index> cluster_ids;
	cluster_ids.reserve(ordered_clusters.size());
	for (const OrderedCluster& ordered_cluster : ordered_clusters)
		cluster_ids.push_back(ordered_cluster.cluster_id);
	Geometry macro_geometry = buildGeometry(
		mesh, cluster_ids, signature, parameters);

	std::vector<std::vector<MicroEdge>> micro_edges = buildMicroEdges(
		mesh, ordered_clusters, ordered_micronode_ids, level,
		level_micro_to_global, record.first_micronode);
	std::size_t micro_edge_count = 0;
	for (const auto& edges : micro_edges)
		micro_edge_count += edges.size();

	const std::size_t micro_node_bytes =
		(ordered_micronode_ids.size() + 1) * MicroNodeRecordSize;
	const std::size_t micro_edge_bytes = micro_edge_count * MicroEdgeRecordSize;
	const std::size_t dag_size = micro_node_bytes + micro_edge_bytes;

	if (!texture_slots.empty()) {
		if (!mesh.has_textures || texture_encoding == nullptr)
			throw std::runtime_error("NXS5: texture metadata exists without texture data");
		const NodeTexture& node_texture = mesh.node_textures[macro_id];
		record.texture_width = node_texture.width;
		record.texture_height = node_texture.height;
	} else if (mesh.has_textures) {
		throw std::runtime_error("NXS5: textured mesh has no active texture slots");
	}

	std::vector<std::vector<std::uint8_t>> encoded_textures;
	encoded_textures.reserve(texture_slots.size());
	for (std::size_t slot = 0; slot < texture_slots.size(); ++slot) {
		encoded_textures.push_back(encodeTexture(
			mesh, macro_id, slot, texture_slots.size(), *texture_encoding, texture_quality));
	}

	std::vector<std::uint8_t> dag;
	dag.reserve(dag_size);
	std::uint32_t first_edge = 0;
	for (std::size_t i = 0; i < ordered_micronode_ids.size(); ++i) {
		const MicroNode& micronode = mesh.micronodes[ordered_micronode_ids[i]];
		appendF32(dag, micronode.error);
		appendF32(dag, micronode.center.x);
		appendF32(dag, micronode.center.y);
		appendF32(dag, micronode.center.z);
		appendF32(dag, micronode.radius);
		appendU32(dag, first_edge);
		first_edge += static_cast<std::uint32_t>(micro_edges[i].size());
	}
	//Sentinel micronode
	for (int i = 0; i < 5; ++i)
		appendF32(dag, 0.0f);
	appendU32(dag, first_edge);

	for (const auto& edges : micro_edges) {
		for (const MicroEdge& edge : edges) {
			appendU32(dag, edge.node);
			appendU32(dag, edge.first_triangle);
			appendU32(dag, edge.triangle_end);
		}
	}
	if (dag.size() != dag_size)
		throw std::runtime_error("NXS5: micronode DAG size mismatch");

	std::vector<std::uint8_t> payload;
	std::size_t payload_size = 8 + macro_geometry.bytes.size() + dag.size() +
		texture_slots.size() * 4;
	for (const auto& texture : encoded_textures)
		payload_size += texture.size();
	payload.reserve(payload_size);
	appendU32(payload, static_cast<std::uint32_t>(macro_geometry.bytes.size()));
	payload.insert(payload.end(), macro_geometry.bytes.begin(), macro_geometry.bytes.end());
	appendU32(payload, static_cast<std::uint32_t>(dag.size()));
	payload.insert(payload.end(), dag.begin(), dag.end());
	for (const auto& texture : encoded_textures) {
		appendU32(payload, static_cast<std::uint32_t>(texture.size()));
		payload.insert(payload.end(), texture.begin(), texture.end());
	}
	if (payload.size() != payload_size)
		throw std::runtime_error("NXS5: macronode payload size mismatch");

	record.nvert = macro_geometry.vertex_count;
	record.nface = macro_geometry.triangle_count;
	record.error = source.error;
	record.sphere = Sphere(source.center, source.radius);
	record.tight_radius = source.radius;
	return payload;
}

} // namespace

void ExportNxs::export_nxs5(MeshHierarchy& hierarchy,
							const std::string& path,
							const BuildParameters& parameters) {
	if (hierarchy.levels.empty())
		throw std::runtime_error("NXS5: cannot export an empty hierarchy");

	const MappedMesh& base_mesh = *hierarchy.levels.front();
	const float scene_extent = positionExtent(base_mesh.positions);
	if(scene_extent == 0.0f) {
		throw std::runtime_error("Model has no extension");
	}
	Signature signature;
	signature.vertex.setComponent(VertexElement::COORD, Attribute(Attribute::FLOAT, 3));
	if (!parameters.no_normals && (parameters.normals ||
		(base_mesh.has_normals && base_mesh.normals.size() > 0)))
		signature.vertex.setComponent(VertexElement::NORM, Attribute(Attribute::SHORT, 3));
	if (!parameters.no_colors && (parameters.colors || base_mesh.colors.size() > 0))
		signature.vertex.setComponent(VertexElement::COLOR, Attribute(Attribute::UNSIGNED_BYTE, 4));
	if (!parameters.no_texcoords && base_mesh.has_textures)
		signature.vertex.setComponent(VertexElement::TEX, Attribute(Attribute::FLOAT, 2));
	signature.face.setComponent(FaceElement::INDEX, Attribute(Attribute::UNSIGNED_SHORT, 3));

	for (const MappedMesh* level_mesh : hierarchy.levels) {
		if (!level_mesh)
			throw std::runtime_error("NXS5: hierarchy contains a null level");
		if (!parameters.no_texcoords && level_mesh->has_textures != base_mesh.has_textures)
			throw std::runtime_error("NXS5: texture availability differs between levels");
		if (signature.vertex.hasColors() && !base_mesh.colors.empty() &&
			level_mesh->colors.size() != level_mesh->positions.size())
			throw std::runtime_error("NXS5: color attributes differ between levels");
	}

	std::vector<Material::TextureSlot> texture_slots =
		base_mesh.has_textures ? hierarchy.texture_slots : std::vector<Material::TextureSlot>{};
	const TextureEncoding texture_encoding = base_mesh.has_textures
		? getTextureEncoding(parameters.texture_format)
		: TextureEncoding{};

	std::vector<std::uint32_t> level_macro_offsets(hierarchy.levels.size(), 0);
	std::vector<std::vector<std::uint32_t>> level_micro_to_macro(hierarchy.levels.size());
	std::vector<std::vector<std::uint32_t>> level_micro_to_global(hierarchy.levels.size());
	std::vector<std::vector<std::vector<Index>>> level_ordered_micronodes(
		hierarchy.levels.size());
	std::vector<std::vector<std::vector<OrderedCluster>>> level_ordered_clusters(
		hierarchy.levels.size());
	std::vector<Macronode> macronodes;
	std::uint64_t total_micronodes = 0;

	for (std::size_t reverse = hierarchy.levels.size(); reverse > 0; --reverse) {
		const std::size_t level = reverse - 1;
		const MappedMesh& mesh = *hierarchy.levels[level];
		level_macro_offsets[level] = static_cast<std::uint32_t>(macronodes.size());
		level_micro_to_macro[level].assign(mesh.micronodes.size(), NONE);
		level_micro_to_global[level].assign(mesh.micronodes.size(), NONE);
		level_ordered_micronodes[level].resize(mesh.macronodes.size());
		level_ordered_clusters[level].resize(mesh.macronodes.size());

		for (std::size_t macro_index = 0; macro_index < mesh.macronodes.size(); ++macro_index) {
			const MacroNode& source = mesh.macronodes[macro_index];
			if (source.id != macro_index)
				throw std::runtime_error("NXS5: macronode IDs are not in index order");
			Macronode record;
			const std::uint32_t local_macro_id = static_cast<std::uint32_t>(macro_index);
			for (Index micronode_id : source.micronode_ids) {
				if (micronode_id >= mesh.micronodes.size() ||
					level_micro_to_macro[level][micronode_id] != NONE)
					throw std::runtime_error("NXS5: invalid or duplicate macronode membership");
				level_micro_to_macro[level][micronode_id] = local_macro_id;
			}
			macronodes.push_back(record);
		}

		for (std::uint32_t macro_id : level_micro_to_macro[level]) {
			if (macro_id == NONE)
				throw std::runtime_error("NXS5: a micronode is not assigned to a macronode");
		}
	}

	auto macro_target_for_parent = [&](std::size_t level, Index parent_micronode) {
		if (level == 0)
			throw std::runtime_error("NXS5: base-level cluster unexpectedly has a parent");
		const std::size_t parent_level = level - 1;
		if (parent_micronode >= level_micro_to_macro[parent_level].size())
			throw std::runtime_error("NXS5: macroedge parent micronode is out of range");
		const std::uint32_t parent_macro = level_micro_to_macro[parent_level][parent_micronode];
		if (parent_macro == NONE)
			throw std::runtime_error("NXS5: macroedge parent micronode has no macronode");
		return static_cast<std::uint32_t>(
			static_cast<std::uint64_t>(level_macro_offsets[parent_level]) + parent_macro);
	};
	auto macro_destination = [&](std::size_t level, Index cluster_id) {
		const MappedMesh& mesh = *hierarchy.levels[level];
		if (cluster_id >= mesh.clusters.size())
			throw std::runtime_error("NXS5: cluster index is out of range");
		const Cluster& cluster = mesh.clusters[cluster_id];
		if (cluster.node == NONE) {
			if (level != 0)
				throw std::runtime_error("NXS5: non-base cluster has no parent micronode");
			return NONE;
		}
		return macro_target_for_parent(level, cluster.node);
	};

	for (std::size_t reverse = hierarchy.levels.size(); reverse > 0; --reverse) {
		const std::size_t level = reverse - 1;
		const MappedMesh& mesh = *hierarchy.levels[level];
		for (std::size_t macro_index = 0; macro_index < mesh.macronodes.size(); ++macro_index) {
			const MacroNode& source = mesh.macronodes[macro_index];
			std::vector<Index>& ordered = level_ordered_micronodes[level][macro_index];
			ordered = source.micronode_ids;
			auto first_destination = [&](Index micronode_id) {
				if (micronode_id >= mesh.micronodes.size())
					throw std::runtime_error("NXS5: macronode references an invalid micronode");
				const MicroNode& micronode = mesh.micronodes[micronode_id];
				if (micronode.cluster_ids.empty())
					throw std::runtime_error("NXS5: micronode contains no clusters");
				return macro_destination(level, micronode.cluster_ids.front());
			};
			std::stable_sort(ordered.begin(), ordered.end(),
				[&](Index a, Index b) {
					return first_destination(a) < first_destination(b);
				});

			Macronode& record = macronodes[level_macro_offsets[level] + macro_index];
			record.first_micronode = static_cast<std::uint32_t>(total_micronodes);
			for (Index micronode_id : ordered) {
				if (level_micro_to_global[level][micronode_id] != NONE)
					throw std::runtime_error("NXS5: micronode was assigned more than once");
				level_micro_to_global[level][micronode_id] =
					static_cast<std::uint32_t>(total_micronodes++);
			}
		}
	}

	if (macronodes.empty())
		throw std::runtime_error("NXS5: hierarchy contains no macronodes");

	std::vector<Patch> macro_edges;
	std::uint64_t total_microedges = 0;
	for (std::size_t reverse = hierarchy.levels.size(); reverse > 0; --reverse) {
		const std::size_t level = reverse - 1;
		const MappedMesh& mesh = *hierarchy.levels[level];
		for (std::size_t macro_index = 0; macro_index < mesh.macronodes.size(); ++macro_index) {
			const std::vector<Index>& ordered = level_ordered_micronodes[level][macro_index];
			std::vector<OrderedCluster>& ordered_clusters =
				level_ordered_clusters[level][macro_index];
			for (Index micronode_id : ordered) {
				const MicroNode& micronode = mesh.micronodes[micronode_id];
				if (micronode.cluster_ids.empty())
					throw std::runtime_error("NXS5: micronode contains no clusters");
				for (Index cluster_id : micronode.cluster_ids) {
					ordered_clusters.push_back({
						cluster_id,
						micronode_id,
						macro_destination(level, cluster_id)
					});
				}
			}
			if (ordered_clusters.empty())
				throw std::runtime_error("NXS5: macronode contains no clusters");

			std::stable_sort(ordered_clusters.begin(), ordered_clusters.end(),
				[&](const OrderedCluster& a, const OrderedCluster& b) {
					if (a.macro_target != b.macro_target)
						return a.macro_target < b.macro_target;
					return level_micro_to_global[level][a.micronode_id] <
						   level_micro_to_global[level][b.micronode_id];
				});

			std::vector<Index> cluster_ids;
			cluster_ids.reserve(ordered_clusters.size());
			for (const OrderedCluster& ordered_cluster : ordered_clusters)
				cluster_ids.push_back(ordered_cluster.cluster_id);
			Macronode& record =
				macronodes[level_macro_offsets[level] + macro_index];
			record.first_macroedge = static_cast<std::uint32_t>(macro_edges.size());
			auto edges = buildEdges(mesh, cluster_ids, level,
				[&](Index parent_micronode) {
					return macro_target_for_parent(level, parent_micronode);
				});
			if (!std::is_sorted(edges.begin(), edges.end(),
				[](const Patch& a, const Patch& b) { return a.node < b.node; }))
				throw std::runtime_error(
					"NXS5: sorting clusters by macroedge destination did not order macroedges");
			macro_edges.insert(macro_edges.end(), edges.begin(), edges.end());

			const std::uint32_t first_micronode =
				macronodes[level_macro_offsets[level] + macro_index].first_micronode;
			const auto micro_edges = buildMicroEdges(
				mesh, ordered_clusters, ordered, level, level_micro_to_global,
				first_micronode);
			for (const auto& edges : micro_edges)
				total_microedges += edges.size();
		}
	}

	Macronode sentinel{};
	sentinel.first_macroedge = static_cast<std::uint32_t>(macro_edges.size());
	sentinel.first_micronode = static_cast<std::uint32_t>(total_micronodes);
	sentinel.sphere = Sphere(Vector3f{0.0f, 0.0f, 0.0f}, 0.0f);
	macronodes.push_back(sentinel);

	Json header;
	header["nvert"] = base_mesh.wedges.size();
	header["nface"] = base_mesh.triangles.size();
	header["n_macronodes"] = macronodes.size();
	header["n_macroedges"] = macro_edges.size();
	header["n_micronodes"] = total_micronodes;
	header["n_microedges"] = total_microedges;
	header["signature"] = signatureToJson(signature);
	header["texture_format"] = base_mesh.has_textures ? texture_encoding.json_name : "none";
	header["texture_slots"] = Json::array();
	for (Material::TextureSlot slot : texture_slots)
		header["texture_slots"].push_back(textureSlotName(slot));
	header["geometry_compression"] =
		parameters.compress_geometry ? "corto" : "none";
	header["materials"] = Json::array();
	for (const Material& material : hierarchy.materials)
		header["materials"].push_back(materialToJson(material));

	std::string json_header = header.dump();
	while (json_header.size() % 4 != 0)
		json_header.push_back(' ');

	std::vector<std::uint8_t> prefix = {'n', 'x', 's', '\n'};
	//file format version.
	appendU16(prefix, 5);
	appendU16(prefix, 1);
	appendU32(prefix, static_cast<std::uint32_t>(json_header.size()));

	std::ofstream file(path, std::ios::binary | std::ios::trunc);
	if (!file)
		throw std::runtime_error("NXS5: could not open output file: " + path);
	writeBytes(file, prefix);
	file.write(json_header.data(), static_cast<std::streamsize>(json_header.size()));
	if (!file)
		throw std::runtime_error("NXS5: failed to write JSON header");

	const std::uint64_t table_offset = tellOffset(file);
	const std::size_t macro_table_bytes =
		macronodes.size() * MacronodeRecordSize;
	const std::size_t macro_edge_bytes =
		macro_edges.size() * MacroEdgeRecordSize;
	std::vector<std::uint8_t> empty_tables(macro_table_bytes + macro_edge_bytes, 0);
	writeBytes(file, empty_tables);

	for (std::size_t reverse = hierarchy.levels.size(); reverse > 0; --reverse) {
		const std::size_t level = reverse - 1;
		const MappedMesh& mesh = *hierarchy.levels[level];
		for (std::size_t macro_index = 0; macro_index < mesh.macronodes.size(); ++macro_index) {
			const std::size_t global_macro_id = level_macro_offsets[level] + macro_index;
			Macronode& record = macronodes[global_macro_id];
			record.offset = tellOffset(file);
			std::vector<std::uint8_t> payload = buildMacroPayload(
				mesh, mesh.macronodes[macro_index],
				level_ordered_micronodes[level][macro_index],
				level_ordered_clusters[level][macro_index], macro_index, level,
				level_micro_to_global, signature, texture_slots,
				base_mesh.has_textures ? &texture_encoding : nullptr,
				parameters.texture_quality, parameters, record);
			record.size = static_cast<std::uint32_t>(payload.size());
			writeBytes(file, payload);
		}
	}

	const std::uint64_t file_end = tellOffset(file);
	macronodes.back().offset = file_end;
	std::vector<std::uint8_t> macro_table;
	macro_table.reserve(macro_table_bytes);
	for (const Macronode& record : macronodes)
		appendMacronode(macro_table, record);
	std::vector<std::uint8_t> macro_edge_table;
	macro_edge_table.reserve(macro_edge_bytes);
	for (const Patch& edge : macro_edges)
		appendEdge(macro_edge_table, edge);
	if (macro_table.size() != macro_table_bytes || macro_edge_table.size() != macro_edge_bytes)
		throw std::runtime_error("NXS5: DAG table size mismatch");

	file.seekp(static_cast<std::streamoff>(table_offset), std::ios::beg);
	if (!file)
		throw std::runtime_error("NXS5: could not seek to DAG tables");
	writeBytes(file, macro_table);
	writeBytes(file, macro_edge_table);
	file.seekp(static_cast<std::streamoff>(file_end), std::ios::beg);
	file.flush();
	if (!file)
		throw std::runtime_error("NXS5: failed to finalize output file");
}

} // namespace nx
