#pragma once

#include "build_parameters.h"
#include "mesh_hierarchy.h"
#include <corto/encoder.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

namespace nx {

struct EncodedGeometry {
	std::vector<std::uint8_t> bytes;
	std::uint32_t vertex_count;
	std::uint32_t triangle_count;
};

template<typename Positions>
float positionExtent(const Positions& positions) {
	if (positions.empty())
		return 0.0f;
	float minimum[3] = {positions[0].x, positions[0].y, positions[0].z};
	float maximum[3] = {positions[0].x, positions[0].y, positions[0].z};
	for (const auto& position : positions) {
		const float values[3] = {position.x, position.y, position.z};
		for (int axis = 0; axis < 3; ++axis) {
			minimum[axis] = std::min(minimum[axis], values[axis]);
			maximum[axis] = std::max(maximum[axis], values[axis]);
		}
	}
	return std::max({maximum[0] - minimum[0],
					 maximum[1] - minimum[1],
					 maximum[2] - minimum[2]});
}

template<typename Nodes>
float minimumPositiveNodeError(const Nodes& nodes, float initial_error = 0.0f) {
	float minimum_error = std::numeric_limits<float>::infinity();
	if (initial_error > 0.0f && std::isfinite(initial_error))
		minimum_error = initial_error;
	for (const auto& node : nodes)
		if (node.error > 0.0f && std::isfinite(node.error))
			minimum_error = std::min(minimum_error, node.error);
	return std::isfinite(minimum_error) ? minimum_error : 0.0f;
}

inline float positionStep(const BuildParameters& parameters,
						  float scene_extent,
						  float minimum_node_error) {
	float step;
	if (parameters.position_step != 0.0f)
		step = parameters.position_step;
	else if (parameters.position_bits != 0)
		step = scene_extent / std::pow(2.0f, parameters.position_bits);
	else if (minimum_node_error > 0.0f)
		step = parameters.error_factor * minimum_node_error * 0.5f;
	else
		step = scene_extent / std::pow(2.0f, 21.0f);

	if (!(step > 0.0f) || !std::isfinite(step))
		throw std::runtime_error("Corto: position quantization step must be positive and finite");
	// Match nxsedit's power-of-two quantization grid.
	return std::pow(2.0f, static_cast<int>(std::log2(step)));
}

inline void resolvePositionStep(BuildParameters& parameters,
								const MeshHierarchy& hierarchy) {
	if (!parameters.compress_geometry)
		return;
	if (hierarchy.levels.empty() || !hierarchy.levels.front() || !hierarchy.levels.back())
		throw std::runtime_error("Corto: cannot resolve position step without a mesh hierarchy");

	const MappedMesh& base_mesh = *hierarchy.levels.front();
	const float scene_extent = positionExtent(base_mesh.positions);
	if (scene_extent == 0.0f)
		throw std::runtime_error("Model has no extension");

	const MappedMesh& first_mesh = *hierarchy.levels.back();
	float minimum_error;
	if (parameters.nxs5 || parameters.export_macronodes) {
		const float first_error = first_mesh.macronodes.empty()
			? 0.0f : first_mesh.macronodes.front().error;
		minimum_error = minimumPositiveNodeError(base_mesh.macronodes, first_error);
	} else {
		const float first_error = first_mesh.micronodes.empty()
			? 0.0f : first_mesh.micronodes.front().error;
		minimum_error = minimumPositiveNodeError(base_mesh.micronodes, first_error);
	}

	parameters.position_step =
		positionStep(parameters, scene_extent, minimum_error);
}

inline EncodedGeometry encodeCortoGeometry(
	const float* positions,
	std::int16_t* normals,
	std::uint8_t* colors,
	const float* texcoords,
	std::vector<std::uint16_t>& indices,
	std::uint32_t vertex_count,
	std::uint32_t triangle_count,
	const BuildParameters& parameters,
	const std::vector<std::uint32_t>& group_ends = {}) {
	crt::Encoder encoder(vertex_count, triangle_count);
	if (triangle_count) {
		if (group_ends.empty()) {
			encoder.addGroup(static_cast<int>(triangle_count));
		} else {
			for (std::uint32_t end : group_ends)
				encoder.addGroup(static_cast<int>(end));
			if (group_ends.back() != triangle_count)
				throw std::runtime_error("Corto: patch groups do not cover all triangles");
		}
	}

	const bool positions_added = triangle_count
        ? encoder.addPositions(positions, indices.data(), parameters.position_step)
        : encoder.addPositions(positions, parameters.position_step);
	if (!positions_added)
		throw std::runtime_error("Corto: could not add positions");
	if (normals && !encoder.addNormals(
			normals, parameters.normal_bits,
			triangle_count ? crt::NormalAttr::ESTIMATED : crt::NormalAttr::DIFF))
		throw std::runtime_error("Corto: could not add normals");
	if (colors && !encoder.addColors(
			colors, parameters.luma_bits, parameters.chroma_bits,
			parameters.chroma_bits, parameters.alpha_bits))
		throw std::runtime_error("Corto: could not add colors");
	if (texcoords && !encoder.addUvs(texcoords, parameters.texture_step / 512.0f))
		throw std::runtime_error("Corto: could not add texture coordinates");
	encoder.encode();
	if (encoder.nface != triangle_count)
		throw std::runtime_error(
			"Corto: degenerate faces cannot be removed without updating patch ranges");

	EncodedGeometry encoded;
	encoded.bytes.assign(encoder.stream.data(),
						 encoder.stream.data() + encoder.stream.size());
	encoded.vertex_count = encoder.nvert;
	encoded.triangle_count = encoder.nface;
	return encoded;
}

} // namespace nx
