#include "macro_clustering.h"

#include "mappedmesh.h"

#include <metis.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <string>
#include <stdexcept>
#include <vector>
#include <iostream>

namespace nx {
namespace {

// METIS's default cut imbalance (UFACTOR) is 3%.
constexpr double metis_max_load_factor = 1.03;

using WeightedAdjacency = std::vector<std::map<Index, double>>;

WeightedAdjacency build_micronode_adjacency(const MappedMesh& mesh) {
	const std::size_t num_micronodes = mesh.micronodes.size();
	const std::size_t num_clusters = mesh.clusters.size();
	const Index UNASSIGNED = std::numeric_limits<Index>::max();
	std::vector<Index> cluster_to_micronode(num_clusters, UNASSIGNED);

	for (Index micronode_id = 0; micronode_id < num_micronodes; ++micronode_id) {
		for (Index cluster_id : mesh.micronodes[micronode_id].cluster_ids) {
			if (cluster_id >= num_clusters || cluster_to_micronode[cluster_id] != UNASSIGNED) {
				throw std::runtime_error("Micronodes contain an invalid or duplicate cluster assignment");
			}
			cluster_to_micronode[cluster_id] = micronode_id;
		}
	}

	WeightedAdjacency adjacency(num_micronodes);
	if (mesh.cluster_adjacency.size() != num_clusters) {
		throw std::runtime_error("Cluster adjacency cache is missing or stale");
	}
	for (Index cluster_id = 0; cluster_id < num_clusters; ++cluster_id) {
		const Index source = cluster_to_micronode[cluster_id];
		if (source == UNASSIGNED) {
			throw std::runtime_error("A cluster is not assigned to a micronode");
		}

		for (const auto& [neighbor_cluster, weight] : mesh.cluster_adjacency[cluster_id]) {
			if (neighbor_cluster >= num_clusters) {
				throw std::runtime_error("Cluster adjacency references an invalid cluster");
			}
			const Index target = cluster_to_micronode[neighbor_cluster];
			if (target == UNASSIGNED) {
				throw std::runtime_error("Cluster adjacency references a cluster without a micronode");
			}
			if (source != target) {
				adjacency[source][target] += weight;
			}
		}
	}

	return adjacency;
}

std::vector<idx_t> partition_graph_metis(const std::vector<idx_t>& xadj,
										 const std::vector<idx_t>& adjncy,
										 const std::vector<idx_t>& adjwgt,
										 const std::vector<idx_t>& vertex_weights,
										 std::size_t num_partitions) {
	const std::size_t num_nodes = vertex_weights.size();
	idx_t nvtxs = static_cast<idx_t>(num_nodes);
	idx_t ncon = 1;
	idx_t nparts = static_cast<idx_t>(num_partitions);
	idx_t objective = 0;
	std::vector<idx_t> part(num_nodes);

	idx_t options[METIS_NOPTIONS];
	METIS_SetDefaultOptions(options);
	options[METIS_OPTION_OBJTYPE] = METIS_OBJTYPE_CUT;
	options[METIS_OPTION_NUMBERING] = 0;

	const int result = METIS_PartGraphKway(
		&nvtxs, &ncon,
		const_cast<idx_t*>(xadj.data()),
		const_cast<idx_t*>(adjncy.data()),
		const_cast<idx_t*>(vertex_weights.data()), nullptr,
		const_cast<idx_t*>(adjwgt.data()),
		&nparts, nullptr, nullptr,
		options, &objective, part.data());

	if (result != METIS_OK) {
		throw std::runtime_error("METIS_PartGraphKway failed while creating macronodes (code " +
								 std::to_string(result) + ")");
	}
	return part;
}

std::vector<MacroNode> build_macronodes_from_partition(
	const MappedMesh& mesh,
	const std::vector<idx_t>& part) {
	if (part.size() != mesh.micronodes.size() || part.empty()) {
		throw std::runtime_error("METIS returned an invalid macronode partition");
	}
	const std::size_t num_parts =
		static_cast<std::size_t>(*std::max_element(part.begin(), part.end())) + 1;
	std::vector<std::vector<Index>> groups(num_parts);
	for (Index micronode_id = 0; micronode_id < mesh.micronodes.size(); ++micronode_id) {
		const idx_t macro_id = part[micronode_id];
		if (static_cast<std::size_t>(macro_id) >= num_parts) {
			throw std::runtime_error("METIS returned an invalid macronode assignment");
		}
		groups[static_cast<std::size_t>(macro_id)].push_back(micronode_id);
	}

	std::vector<MacroNode> macronodes;
	macronodes.reserve(num_parts);
	for (std::size_t macro_id = 0; macro_id < num_parts; ++macro_id) {
		if (groups[macro_id].empty()) {
			continue;
		}

		MacroNode macronode{};
		macronode.id = static_cast<Index>(macro_id);
		macronode.micronode_ids = std::move(groups[macro_id]);
		float total_weight = 0.0f;
		for (Index micronode_id : macronode.micronode_ids) {
			const MicroNode& micronode = mesh.micronodes[micronode_id];
			const float weight = static_cast<float>(micronode.triangle_count);
			macronode.triangle_count += micronode.triangle_count;
			macronode.centroid.x += micronode.center.x * weight;
			macronode.centroid.y += micronode.center.y * weight;
			macronode.centroid.z += micronode.center.z * weight;
			total_weight += weight;
		}
		if (total_weight > 0.0f) {
			macronode.centroid.x /= total_weight;
			macronode.centroid.y /= total_weight;
			macronode.centroid.z /= total_weight;
		}

		macronode.center = macronode.centroid;
		for (Index micronode_id : macronode.micronode_ids) {
			const MicroNode& micronode = mesh.micronodes[micronode_id];
			const float dx = micronode.center.x - macronode.center.x;
			const float dy = micronode.center.y - macronode.center.y;
			const float dz = micronode.center.z - macronode.center.z;
			const float extent = std::sqrt(dx * dx + dy * dy + dz * dz) + micronode.radius;
			macronode.radius = std::max(macronode.radius, extent);
		}
		macronodes.push_back(std::move(macronode));
	}

	std::sort(macronodes.begin(), macronodes.end(),
			  [](const MacroNode& a, const MacroNode& b) {
				  return a.micronode_ids.front() < b.micronode_ids.front();
			  });
	for (Index i = 0; i < macronodes.size(); ++i) {
		macronodes[i].id = i;
	}
	update_macronode_errors(macronodes, mesh.micronodes);
	return macronodes;
}

} // namespace

void update_macronode_errors(
	std::vector<MacroNode>& macronodes,
	const std::vector<MicroNode>& micronodes) {
	for (MacroNode& macronode : macronodes) {
		macronode.error = 0.0f;
		for (Index micronode_id : macronode.micronode_ids) {
			if (micronode_id >= micronodes.size()) {
				throw std::runtime_error("Macronode contains an invalid micronode index");
			}
			macronode.error = std::max(macronode.error, micronodes[micronode_id].error);
		}
	}
}

std::vector<MacroNode> create_macronodes_metis(
	MappedMesh& mesh,
	std::size_t faces_per_macronode) {
	if (mesh.micronodes.empty()) {
		throw std::runtime_error("Cannot create macronodes: no micronodes are available");
	}
	if (faces_per_macronode == 0) {
		throw std::invalid_argument("faces_per_macronode must be greater than zero");
	}
	if (mesh.triangles.empty()) {
		throw std::runtime_error("Cannot create macronodes: no triangles are available");
	}

	const std::size_t num_micronodes = mesh.micronodes.size();
	const double estimated_macronodes = std::ceil(
		metis_max_load_factor * static_cast<double>(mesh.triangles.size()) /
		static_cast<double>(faces_per_macronode));
	const std::size_t num_macronodes =
		estimated_macronodes >= static_cast<double>(num_micronodes)
			? num_micronodes
			: std::max<std::size_t>(1, static_cast<std::size_t>(estimated_macronodes));

	std::vector<idx_t> part(num_micronodes, 0);
	if (num_macronodes > 1) {
		WeightedAdjacency adjacency = build_micronode_adjacency(mesh);
		std::vector<Index> csr_xadj;
		std::vector<Index> csr_adjncy;
		std::vector<Index> csr_adjwgt;
		adjacency_to_csr(adjacency, csr_xadj, csr_adjncy, csr_adjwgt);
		if (csr_adjncy.size() > static_cast<std::size_t>(std::numeric_limits<idx_t>::max())) {
			throw std::runtime_error("Micronode adjacency exceeds the METIS index range");
		}

		std::vector<idx_t> xadj;
		std::vector<idx_t> adjncy;
		std::vector<idx_t> adjwgt;
		xadj.assign(csr_xadj.begin(), csr_xadj.end());
		adjncy.assign(csr_adjncy.begin(), csr_adjncy.end());
		adjwgt.assign(csr_adjwgt.begin(), csr_adjwgt.end());
		if (adjncy.empty()) {
			throw std::runtime_error("Micronode adjacency graph has no edges");
		}

		std::vector<idx_t> vertex_weights;
		vertex_weights.reserve(num_micronodes);
		for (const MicroNode& micronode : mesh.micronodes) {
			idx_t weight = static_cast<idx_t>(micronode.triangle_count);
			if (weight < 1) {
				weight = 1;
			}
			vertex_weights.push_back(weight);
		}
		part = partition_graph_metis(
			xadj, adjncy, adjwgt, vertex_weights, num_macronodes);
	}

	return build_macronodes_from_partition(mesh, part);
}

} // namespace nx
