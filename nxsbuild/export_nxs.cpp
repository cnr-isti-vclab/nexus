#include "export_nxs.h"
#include "mesh_hierarchy.h"
#include "build_parameters.h"
#include "geometry_compression.h"
#include "../src/core/dag.h"
#include "../src/core/log.h"
#include <fstream>
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <map>
#include <stdio.h>
#include <cstring>
#include <stdexcept>
#include <QImage>
#include <QImageWriter>
#include <QBuffer>
#include <QByteArray>

/*
NXS file save logic (legacy reference):
 - Write header struct (with counts, version, etc)
 - Write node array (Node structs)
 - Write patch array (Patch structs)
 - (Textures: skip for now)
 - For each node, write geometry chunk (buffered triangle/vertex data)
 - (Textures: skip)
 - Finalize file

For our stub/first version:
 - Only header, nodes, patches, and geometry chunks are needed.
 - Geometry chunk layout and struct definitions must match NXS spec.
 - See legacy NexusBuilder::save for offset/padding logic.
*/

namespace nx {

namespace {

std::int16_t encodeNormal(float value) {
	const float scaled = std::clamp(value, -1.0f, 1.0f) * 32767.0f;
	return static_cast<std::int16_t>(std::lround(scaled));
}

} // namespace

void ExportNxs::export_nxs(MeshHierarchy& hierarchy,
						   const std::string& path,
						   const BuildParameters& parameters,
						   bool writeLegacy,
						   bool writeMacronodes) {
	legacy = writeLegacy;
	export_macronodes = writeMacronodes;

	out = fopen(path.c_str(), "wb");
	if (!out) {
		throw std::runtime_error("ExportNxs: failed to open output file: " + path);
	}

	header.magic = legacy ? NEXUS_LEGACY_MAGIC : NEXUS_FORMAT_MAGIC;
	header.version = legacy ? NEXUS_LEGACY_FORMAT_VERSION : NEXUS_FORMAT_VERSION;

	Signature &signature = header.signature;
	if(legacy)
		signature.unsetFlag(Signature::INTERLEAVED);
	else
		signature.setFlag(Signature::INTERLEAVED);
	if(parameters.compress_geometry)
		signature.setFlag(Signature::CORTO);
	else
		signature.unsetFlag(Signature::CORTO);
	signature.vertex.setComponent(VertexElement::COORD, Attribute(Attribute::FLOAT, 3));
	signature.face.setComponent(FaceElement::INDEX, Attribute(Attribute::UNSIGNED_SHORT, 3));
	const MappedMesh& base_mesh = *hierarchy.levels.front();
	const float scene_extent = positionExtent(base_mesh.positions);
	if(scene_extent == 0.0f) {
        	throw std::runtime_error("Model has no extension");
	}
	if(!parameters.no_normals && (parameters.normals ||
		(base_mesh.has_normals && !base_mesh.normals.empty())))
		signature.vertex.setComponent(VertexElement::NORM, Attribute(Attribute::SHORT, 3));
	if(!parameters.no_colors && (parameters.colors || !base_mesh.colors.empty()))
		signature.vertex.setComponent(VertexElement::COLOR, Attribute(Attribute::UNSIGNED_BYTE, 4));
	if(!parameters.no_texcoords && base_mesh.has_textures)
		signature.vertex.setComponent(VertexElement::TEX, Attribute(Attribute::FLOAT, 2));

	header.nvert = header.nface = header.n_nodes = header.n_patches = header.n_textures = 0;
	nodes.clear();
	patches.clear();
	textures.clear();
	texture_payloads.clear();

	//temporarily write header to disk



	level_node_offset.resize(hierarchy.levels.size());
	level_micronode_to_macronode.clear();
	level_micronode_to_macronode.resize(hierarchy.levels.size());
	//count nodes and patchs.
	for(int level = hierarchy.levels.size()-1; level >= 0; level--) {
		level_node_offset[level] = header.n_nodes;
		const MappedMesh &mesh = *hierarchy.levels[level];
		const std::size_t node_count = export_macronodes ? mesh.macronodes.size() : mesh.micronodes.size();
		if(mesh.has_textures && mesh.node_textures.size() != node_count)
			throw std::runtime_error("ExportNxs: texture data does not match the selected node grouping");
		header.n_nodes += node_count;
		header.n_patches += mesh.clusters.size();
		if(export_macronodes) {
			std::vector<std::uint32_t>& micro_to_macro = level_micronode_to_macronode[level];
			micro_to_macro.assign(mesh.micronodes.size(), NONE);
			for(std::uint32_t macro_id = 0; macro_id < mesh.macronodes.size(); ++macro_id) {
				const MacroNode& macronode = mesh.macronodes[macro_id];
				if(macronode.id != macro_id)
					throw std::runtime_error("ExportNxs: macronode IDs are not in index order");
				for(std::uint32_t micro_id: macronode.micronode_ids) {
					if(micro_id >= micro_to_macro.size() || micro_to_macro[micro_id] != NONE)
						throw std::runtime_error("ExportNxs: invalid or duplicate micronode membership");
					micro_to_macro[micro_id] = macro_id;
				}
			}
			for(std::uint32_t macro_id: micro_to_macro) {
				if(macro_id == NONE)
					throw std::runtime_error("ExportNxs: a micronode is not assigned to a macronode");
			}
		}
	}
	if(signature.vertex.hasTextures())
		header.n_textures = header.n_nodes + 1; // +1 sentinel texture entry
	header.n_nodes++; //sink

	//temporarily write nodes, we will come back after we have the numbers.
	const size_t header_size = Header::serializedSize();
	uint64_t index_size = header_size + sizeof(Node)*header.n_nodes + sizeof(Patch)*header.n_patches + sizeof(Texture)*header.n_textures;
	pad(index_size);
	fseek(out, index_size, SEEK_SET);

	//write the nodes to disk
	for(int level = hierarchy.levels.size()-1; level >= 0; level--) {
		MappedMesh &mesh = *hierarchy.levels[level];
		if(export_macronodes) {
			for(size_t m = 0; m < mesh.macronodes.size(); m++)
				exportMacronode(level, static_cast<std::uint32_t>(m), mesh, out,
								parameters);
		} else {
			for(size_t m = 0; m < mesh.micronodes.size(); m++)
				exportMicronode(level, static_cast<std::uint32_t>(m), mesh, out,
								parameters);
		}
	}

	if(signature.vertex.hasTextures()) {
		assert(textures.size() == texture_payloads.size());
		for(size_t i = 0; i < texture_payloads.size(); ++i) {
			alignFile();
			textures[i].offset = static_cast<uint32_t>(ftell(out) / NEXUS_PADDING);
			const std::vector<uint8_t>& payload = texture_payloads[i];
			if(!payload.empty())
				fwrite(payload.data(), 1, payload.size(), out);
		}
		alignFile();
		Texture sentinel;
		sentinel.offset = static_cast<uint32_t>(ftell(out) / NEXUS_PADDING);
		textures.push_back(sentinel);
		assert(textures.size() == header.n_textures);
	}

	for(Patch &patch: patches)
		if(patch.node == 0xFFFFFFFF)
			patch.node = nodes.size(); //sink

	Node sink;
	sink.offset = ftell(out)/NEXUS_PADDING;
	sink.first_patch = patches.size();
	nodes.push_back(sink);

	assert(nodes.size() == header.n_nodes);



	saturateNodes();
	printDag(hierarchy);
	//printDagHierarchy(hierarchy);

	//finish header:
	header.nvert = hierarchy.levels[0]->wedges.size();
	header.nface = hierarchy.levels[0]->triangles.size();
	header.n_nodes = nodes.size();
	header.n_patches = patches.size();
	header.n_textures = textures.size();
	const nx::Vector3f &center = nodes[0].sphere.Center();
	header.sphere = nx::Sphere(center, nodes[0].tight_radius);

	fseek(out, 0, SEEK_SET);
	char serialized_header[Header::serializedSize()];
	header.serialize(serialized_header);
	fwrite(serialized_header, 1, sizeof(serialized_header), out);
	fwrite((char*)&(nodes[0]), 1, sizeof(Node)*nodes.size(), out);
	fwrite((char*)&(patches[0]), 1, sizeof(Patch)*patches.size(), out);
	if(!textures.empty())
		fwrite((char*)&(textures[0]), 1, sizeof(Texture)*textures.size(), out);

	fclose(out);
}

std::vector<uint8_t> ExportNxs::encodeBaseColorJpeg(const MappedMesh& mesh, uint32_t node_id, int quality) {
	assert(mesh.has_textures);
	assert(node_id < mesh.node_textures.size());
	const NodeTexture& node_texture = mesh.node_textures[node_id];
	assert(node_texture.width > 0 && node_texture.height > 0);
	if(node_texture.components != 3)
		throw std::runtime_error("nxs old format supports only 1 texture (3 components)");

	const std::size_t pixel_count = static_cast<std::size_t>(node_texture.width) * static_cast<std::size_t>(node_texture.height);
	const std::size_t base_slot_bytes = pixel_count * 3;
	assert(mesh.texels.size() >= node_texture.offset + base_slot_bytes);

	const uint8_t* src = mesh.texels.data() + node_texture.offset;
	assert(node_texture.offset + node_texture.width*node_texture.height*3 <= mesh.texels.size());

	QImage image(node_texture.width, node_texture.height, QImage::Format_RGB888);
	for(int y = 0; y < node_texture.height; ++y) {
		uint8_t* dst_row = image.scanLine(node_texture.height - y -1);
		const std::size_t row_offset = static_cast<std::size_t>(y) * static_cast<std::size_t>(node_texture.width) * 3;
		std::memcpy(dst_row, src + row_offset, static_cast<std::size_t>(node_texture.width) * 3);
	}

	QByteArray encoded;
	QBuffer buffer(&encoded);
	bool opened = buffer.open(QIODevice::WriteOnly);
	assert(opened);
	QImageWriter writer(&buffer, "jpg");
	writer.setQuality(quality);
#if QT_VERSION >= QT_VERSION_CHECK(5, 5, 0)
	writer.setOptimizedWrite(true);
	writer.setProgressiveScanWrite(true);
#endif
	bool ok = writer.write(image);
	assert(ok);
	buffer.close();

	return std::vector<uint8_t>(encoded.begin(), encoded.end());
}

void ExportNxs::printDag(MeshHierarchy &hierarchy) {
	nx::debug << "DAG (levels 0.." << (hierarchy.levels.size() ? (hierarchy.levels.size() - 1) : 0) << ")"
			  << std::endl;

	nx::debug << "Nodes: " << nodes.size() << ", Patches: " << patches.size() << std::endl;

	for (size_t i = 0; i < nodes.size()-1; ++i) {
		nx::Node &node = nodes[i];
		nx::debug << "Node " << i
				  << " nvert=" << node.nvert
				  << " nface=" << node.nface
				  << " error=" << node.error
				  << " first_patch=" << node.first_patch
				  << " last_patch=" << node.last_patch()
				  << std::endl;

		for (uint32_t p = node.first_patch; p < node.last_patch(); ++p) {
			const nx::Patch &patch = patches[p];
			nx::debug << "  Patch " << p
					  << " -> node " << patch.node
					  << std::endl;
		}
	}
}

void ExportNxs::printDagHierarchy(MeshHierarchy &hierarchy) {
	nx::debug << "DAG (hierarchy micronodes/clusters)" << std::endl;
	for (int level = hierarchy.levels.size()- 1; level >= 0; --level) {
		MappedMesh &mesh = *hierarchy.levels[level];
		nx::debug << "Level " << level
				  << " | micronodes=" << mesh.micronodes.size()
				  << " | clusters=" << mesh.clusters.size()
				  << std::endl;

		for (size_t m = 0; m < mesh.micronodes.size(); ++m) {
			MicroNode &mn = mesh.micronodes[m];
			nx::debug << "  Node " << m
					  << " nvert=" << mn.vertex_count
					  << " nface=" << mn.triangle_count
					  << " error=" << mn.error
					  << std::endl;
			nx::debug << "    patches=[";
			for (size_t i = 0; i < mn.cluster_ids.size(); ++i) {
				Index cid = mn.cluster_ids[i];
				Cluster &cluster = mesh.clusters[cid];
				nx::debug << cid << " -> " << cluster.node;
				if (i + 1 < mn.cluster_ids.size()) nx::debug << ", ";
			}
			nx::debug << "]";

			nx::debug << std::endl;
		}
	}
}



void ExportNxs::exportMicronode(int level, std::uint32_t micronode_id, MappedMesh &mesh, FILE *out,
								const BuildParameters& parameters) {
	const MicroNode& micronode = mesh.micronodes[micronode_id];
	exportNode(level, micronode_id, micronode.cluster_ids, micronode.error,
			   micronode.center, micronode.radius, mesh, out, parameters);
}

void ExportNxs::exportMacronode(int level, std::uint32_t macronode_id, MappedMesh& mesh, FILE* out,
								const BuildParameters& parameters) {
	const MacroNode& macronode = mesh.macronodes[macronode_id];
	std::vector<std::uint32_t> cluster_ids;
	for(std::uint32_t micronode_id: macronode.micronode_ids) {
		if(micronode_id >= mesh.micronodes.size())
			throw std::runtime_error("ExportNxs: macronode contains an invalid micronode");
		const MicroNode& micronode = mesh.micronodes[micronode_id];
		cluster_ids.insert(cluster_ids.end(), micronode.cluster_ids.begin(), micronode.cluster_ids.end());
	}
	if(cluster_ids.empty())
		throw std::runtime_error("ExportNxs: macronode contains no clusters");
	exportNode(level, macronode_id, cluster_ids, macronode.error,
			   macronode.center, macronode.radius, mesh, out, parameters);
}

void ExportNxs::exportNode(int level,
						   std::uint32_t node_id,
						   const std::vector<std::uint32_t>& cluster_ids,
						   float error,
						   const Vector3f& center,
						   float radius,
						   MappedMesh& mesh,
						   FILE* out,
						   const BuildParameters& parameters) {
	nx::Node node;
	node.first_patch = patches.size();
	Index texture_index = NONE;
	if(mesh.has_textures) {
		texture_index = static_cast<Index>(textures.size());
		textures.push_back(Texture());
		texture_payloads.push_back(encodeBaseColorJpeg(mesh, node_id));
	}

	std::map<Index, Index> wedges_ids; //this are the local wedges.
	size_t n_triangles = 0;
	int count = 0;
	for(std::uint32_t c: cluster_ids) {
		const Cluster &cluster = mesh.clusters[c];
		n_triangles += cluster.triangle_count;
		size_t end = cluster.triangle_offset + cluster.triangle_count;
		for(size_t t = cluster.triangle_offset; t < end; t++) {
			assert(t < mesh.triangles.size());
			const Triangle &tri = mesh.triangles[t];
			for(int k = 0; k < 3; k++) {
				if(!wedges_ids.count(tri.w[k]))
					wedges_ids[tri.w[k]] = count++;
			}
		}
	}
	size_t n_wedges = wedges_ids.size();
	std::vector<Vector3f> vertices(n_wedges);
	std::vector<Vector3s> normals(n_wedges);
	std::vector<Rgba8> colors;
	std::vector<Vector2f> texcoords;
	if(header.signature.vertex.hasColors())
		colors.resize(n_wedges, Rgba8{0, 0, 0, 0});
	if(header.signature.vertex.hasTextures())
		texcoords.resize(n_wedges);

	//write the wedges
	for(const auto [old_index, new_index]: wedges_ids) {
		const Wedge &wedge = mesh.wedges[old_index];
		vertices[new_index] = mesh.positions[wedge.p];
		Vector3f n{0, 0, 0};
		if(mesh.has_normals && wedge.n != NONE) {
			n = mesh.normals[wedge.n];
		}
		normals[new_index] = {
			encodeNormal(n.x),
			encodeNormal(n.y),
			encodeNormal(n.z)
		};
		if(header.signature.vertex.hasColors() && !mesh.colors.empty()) {
			if(wedge.p >= mesh.colors.size())
				throw std::runtime_error("ExportNxs: color attribute is missing for a position");
			colors[new_index] = mesh.colors[wedge.p];
		}
		if(header.signature.vertex.hasTextures()) {
			texcoords[new_index] = mesh.texcoords[wedge.t];
		}
	}

	const size_t vertex_stride = legacy
		? header.signature.vertex.size()
		: header.signature.vertex.vertexSize();
	const size_t vertex_bytes = n_wedges * vertex_stride;
	uint64_t geometry_size = vertex_bytes + n_triangles * header.signature.face.size();
	pad(geometry_size);
	std::vector<char> buffer(geometry_size, 0);

	const void *components[VertexElement::COMPONENT_COUNT] = {};
	components[VertexElement::COORD] = vertices.data();
	if(header.signature.vertex.hasNormals())
		components[VertexElement::NORM] = normals.data();
	if(header.signature.vertex.hasColors())
		components[VertexElement::COLOR] = colors.data();
	if(header.signature.vertex.hasTextures())
		components[VertexElement::TEX] = texcoords.data();
	if(legacy) {
		const unsigned int component_order[VertexElement::COMPONENT_COUNT] = {
			VertexElement::COORD, VertexElement::TEX, VertexElement::NORM, VertexElement::COLOR,
			VertexElement::DATA0, VertexElement::DATA0 + 1, VertexElement::DATA0 + 2, VertexElement::DATA0 + 3
		};
		size_t planar_offset = 0;
		for(unsigned int component : component_order) {
			const size_t component_size = header.signature.vertex.attributes[component].size();
			if(!component_size)
				continue;
			const size_t bytes = n_wedges * component_size;
			std::memcpy(buffer.data() + planar_offset, components[component], bytes);
			planar_offset += bytes;
		}
	} else {
		header.signature.vertex.interleave(static_cast<uint32_t>(n_wedges), components, buffer.data());
	}

	uint16_t *triangles = reinterpret_cast<uint16_t *>(buffer.data() + vertex_bytes);
	int tri_count = 0;
	for(std::uint32_t c: cluster_ids) {
		const Cluster &cluster = mesh.clusters[c];
		nx::Patch patch;
		if(cluster.node == NONE) {
			if(level != 0)
				throw std::runtime_error("ExportNxs: non-base-level cluster has no parent node");
			patch.node = header.n_nodes-1; //first level, sink node
		} else {
				std::uint32_t parent_node_id = cluster.node;
				if(export_macronodes) {
					if(level == 0 || cluster.node >= level_micronode_to_macronode[level - 1].size())
						throw std::runtime_error("ExportNxs: cluster parent micronode is out of range");
					parent_node_id = level_micronode_to_macronode[level - 1][cluster.node];
					if(parent_node_id == NONE)
						throw std::runtime_error("ExportNxs: parent micronode has no macronode");
				} else if(level == 0) {
					throw std::runtime_error("ExportNxs: base-level cluster unexpectedly has a parent node");
				}
				patch.node = parent_node_id + level_node_offset[level-1];
		}
		patch.texture = mesh.has_textures ? texture_index : NONE;

		size_t end = cluster.triangle_offset + cluster.triangle_count;
		for(size_t t = cluster.triangle_offset; t < end; t++) {
			const Triangle &tri = mesh.triangles[t];
			for(int k = 0; k < 3; k++) {
				*triangles = wedges_ids[tri.w[k]];
				triangles++;
			}
			tri_count++;
		}
		patch.triangle_offset = tri_count;
		if(patches.size() > node.first_patch && patches.back().node == patch.node)
			patches.back().triangle_offset = patch.triangle_offset;
		else
			patches.push_back(patch);
	}

	node.nvert = n_wedges;
	node.nface = n_triangles;
	node.offset = ftell(out)/NEXUS_PADDING;
	node.error = error;

	nx::Vector3f sphere_center{center.x, center.y, center.z};
	node.sphere = nx::Sphere(sphere_center, radius);
	node.tight_radius = radius;

	nodes.push_back(node);

	if(parameters.compress_geometry) {
		std::vector<std::uint32_t> group_ends;
		group_ends.reserve(patches.size() - node.first_patch);
		for(std::uint32_t patch = node.first_patch; patch < patches.size(); ++patch)
			group_ends.push_back(patches[patch].triangle_offset);
		std::vector<std::uint16_t> indices(
			reinterpret_cast<std::uint16_t *>(buffer.data() + vertex_bytes),
			reinterpret_cast<std::uint16_t *>(buffer.data() + vertex_bytes) +
				n_triangles * 3);
		EncodedGeometry encoded = encodeCortoGeometry(
			reinterpret_cast<const float *>(vertices.data()),
			header.signature.vertex.hasNormals()
				? reinterpret_cast<std::int16_t *>(normals.data()) : nullptr,
			header.signature.vertex.hasColors()
				? reinterpret_cast<std::uint8_t *>(colors.data()) : nullptr,
			header.signature.vertex.hasTextures()
				? reinterpret_cast<const float *>(texcoords.data()) : nullptr,
			indices, static_cast<std::uint32_t>(n_wedges),
            static_cast<std::uint32_t>(n_triangles), parameters, group_ends);
		if(encoded.vertex_count > std::numeric_limits<std::uint16_t>::max() ||
		   encoded.triangle_count > std::numeric_limits<std::uint16_t>::max())
			throw std::runtime_error("Corto: compressed NXS4 node exceeds 16-bit counts");
		node.nvert = static_cast<std::uint16_t>(encoded.vertex_count);
		node.nface = static_cast<std::uint16_t>(encoded.triangle_count);
		nodes.back().nvert = node.nvert;
		nodes.back().nface = node.nface;
		fwrite(encoded.bytes.data(), 1, encoded.bytes.size(), out);
		alignFile();
	} else {
		fwrite(buffer.data(), 1, geometry_size, out);
	}
}


void ExportNxs::saturateNodes() {
	//assumption: the nodes are ordered such that child comes always after parent
	for(int node = nodes.size()-2; node >= 0; node--)
		saturateNode(node);

	nodes.back().error = 0;
}

//include sphere of the children and ensure error s bigger.
void ExportNxs::saturateNode(uint32_t n) {
	const float epsilon = 1.01f;

	nx::Node &node = nodes[n];
	for(uint32_t i = node.first_patch; i < node.last_patch(); i++) {
		nx::Patch &patch = patches[i];
		if(patch.node == nodes.size()-1) //sink, get out
			return;

		nx::Node &child = nodes[patch.node];
		if(node.error <= child.error)
			node.error = child.error*epsilon;

		//we cannot just add the sphere, because it moves the center and the tight radius will be wrong
		if(!node.sphere.IsIn(child.sphere)) {
			float dist = (child.sphere.Center() - node.sphere.Center()).norm();
			dist += child.sphere.Radius();
			if(dist > node.sphere.Radius())
				node.sphere.Radius() = dist;
		}
	}
	node.sphere.Radius() *= epsilon;
}
} // namespace nx
