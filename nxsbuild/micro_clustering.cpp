#include "micro_clustering.h"
#include "clustering.h"
#include "mappedmesh.h"
#include "../src/core/log.h"

#include <metis.h>
#include <vector>
#include <map>
#include <set>
#include <algorithm>
#include <limits>
#include <cmath>
#include <iostream>
#include <cassert>
#include <queue>
#include <fstream>
#include <filesystem>
#include <stdexcept>

using namespace std;
namespace nx {

namespace {

// METIS's default cut imbalance (UFACTOR) is 3%.
constexpr double metis_max_load_factor = 1.03;

// Build a weighted cluster graph, weighting vertices by triangle count.
void build_cluster_graph_weighted(const MappedMesh& mesh,
								  std::vector<idx_t>& xadj,
								  std::vector<idx_t>& adjncy,
								  std::vector<idx_t>& adjwgt,
								  std::vector<idx_t>& vwgt) {
	std::size_t num_clusters = mesh.clusters.size();

	vwgt.clear();
	vwgt.reserve(num_clusters);
	for (std::size_t ci = 0; ci < num_clusters; ++ci) {
		idx_t w = static_cast<idx_t>(mesh.clusters[ci].triangle_count);
		if (w < 1) w = 1; // ensure positive weight
		vwgt.push_back(w);
	}

	std::vector<Index> csr_xadj;
	std::vector<Index> csr_adjncy;
	std::vector<Index> csr_adjwgt;
	adjacency_to_csr(mesh.cluster_adjacency, csr_xadj, csr_adjncy, csr_adjwgt);
	xadj.assign(csr_xadj.begin(), csr_xadj.end());
	adjncy.assign(csr_adjncy.begin(), csr_adjncy.end());
	adjwgt.assign(csr_adjwgt.begin(), csr_adjwgt.end());
}

// Build MicroNode objects from partition and mesh
std::vector<MicroNode> build_micronodes_from_partition(const MappedMesh& mesh,
													   const std::vector<idx_t>& part) {

	//find the ACTUAL number of parts:
	std::size_t num_parts = static_cast<std::size_t>(*std::max_element(part.begin(), part.end())) + 1;
	std::size_t num_clusters = mesh.clusters.size();

	// Group clusters by partition
	std::vector<std::vector<Index>> micronode_clusters(num_parts);
	for (std::size_t i = 0; i < num_clusters; ++i) {
		Index micronode_id = static_cast<Index>(part[i]);
		micronode_clusters[micronode_id].push_back(static_cast<Index>(i));
	}

	// Create MicroNode objects
	std::vector<MicroNode> micronodes;
	micronodes.reserve(num_parts);

	for (std::size_t i = 0; i < num_parts; ++i) {
		if (micronode_clusters[i].empty())
			throw std::runtime_error("Empty micronode clusters!");

		MicroNode micronode;
		micronode.id = static_cast<Index>(i);
		micronode.cluster_ids = std::move(micronode_clusters[i]);
		micronode.triangle_count = 0;

		// Compute weighted centroid
		micronode.centroid = {0.0f, 0.0f, 0.0f};
		float total_weight = 0.0f;

		for (Index cluster_id : micronode.cluster_ids) {
			const Cluster& c = mesh.clusters[cluster_id];
			float weight = static_cast<float>(c.triangle_count);
			micronode.centroid.x += c.center.x * weight;
			micronode.centroid.y += c.center.y * weight;
			micronode.centroid.z += c.center.z * weight;
			total_weight += weight;
			micronode.triangle_count += c.triangle_count;
		}

		if (total_weight > 0.0f) {
			micronode.centroid.x /= total_weight;
			micronode.centroid.y /= total_weight;
			micronode.centroid.z /= total_weight;
		}

		// Compute bounding sphere
		micronode.center = micronode.centroid;
		micronode.radius = 0.0f;

		for (Index cluster_id : micronode.cluster_ids) {
			const Cluster& c = mesh.clusters[cluster_id];
			float dx = c.center.x - micronode.center.x;
			float dy = c.center.y - micronode.center.y;
			float dz = c.center.z - micronode.center.z;
			float dist = std::sqrt(dx*dx + dy*dy + dz*dz);
			float extent = dist + c.radius;
			micronode.radius = std::max(micronode.radius, extent);
		}

		micronodes.push_back(std::move(micronode));
	}

	

	// Sort micronodes by first cluster id (clusters are expected to be ordered)
	std::sort(micronodes.begin(), micronodes.end(), [](const MicroNode& a, const MicroNode& b) {
		return a.cluster_ids.front() < b.cluster_ids.front();
	});
	for (Index i = 0; i < micronodes.size(); ++i) {
		micronodes[i].id = i;
	}

	return micronodes;
}

// Call METIS to partition graph into specified number of parts
// Returns partition assignment for each node, and sets objval to edge-cut
std::vector<idx_t> partition_graph_metis(
	std::size_t num_nodes,
	const std::vector<idx_t>& xadj,
	const std::vector<idx_t>& adjncy,
	const std::vector<idx_t>& adjwgt,
	const std::vector<idx_t>& vwgt,
	std::size_t num_partitions) {

	idx_t nvtxs = static_cast<idx_t>(num_nodes);
	idx_t ncon = 1;
	idx_t nparts = static_cast<idx_t>(num_partitions);

	std::vector<idx_t> part(num_nodes);

	idx_t options[METIS_NOPTIONS];
	METIS_SetDefaultOptions(options);
	options[METIS_OPTION_OBJTYPE] = METIS_OBJTYPE_CUT;
	options[METIS_OPTION_NUMBERING] = 0;

	int objval;
	int ret = METIS_PartGraphKway(
		&nvtxs, &ncon,
		const_cast<idx_t*>(xadj.data()),
		const_cast<idx_t*>(adjncy.data()),
		const_cast<idx_t*>(vwgt.data()), nullptr,
		const_cast<idx_t*>(adjwgt.data()),
		&nparts,
		nullptr, nullptr,
		options,
		&objval,
		part.data()
		);

	if (ret != METIS_OK) {
		std::cerr << "METIS_PartGraphKway failed with code " << ret << std::endl;
		return {};
	}
	return part;
}

} // anonymous namespace


std::vector<MicroNode> create_micronodes_metis(MappedMesh& mesh,
											   std::size_t clusters_per_micronode,
											   std::size_t triangles_per_cluster) {
	nx::debug << "\n=== Building micronodes ===" << std::endl;

	std::size_t num_clusters = mesh.clusters.size();
	if (num_clusters == 0) {
		throw std::runtime_error("Error: No clusters to partition into micronodes");
	}

	const double triangle_budget =
		static_cast<double>(clusters_per_micronode) * triangles_per_cluster;
	const double required_micronodes = std::ceil(
		metis_max_load_factor * static_cast<double>(mesh.triangles.size()) /
		triangle_budget);
	const std::size_t num_micronodes =
		required_micronodes >= static_cast<double>(num_clusters)
			? num_clusters
			: std::max<std::size_t>(1, static_cast<std::size_t>(required_micronodes));
	if (num_micronodes <= 1) {
		std::vector<idx_t> part(num_clusters, 0);
		return build_micronodes_from_partition(mesh, part);
	}

	mesh.cluster_adjacency = build_cluster_adjacency(mesh);

	// Build weighted cluster graph
	std::vector<idx_t> xadj;
	std::vector<idx_t> adjncy;
	std::vector<idx_t> adjwgt;
	std::vector<idx_t> vwgt;

	build_cluster_graph_weighted(mesh, xadj, adjncy, adjwgt, vwgt);

	if (adjncy.empty()) {
		throw std::runtime_error("Error: Cluster graph has no edges (disconnected clusters)");
	}

	idx_t objval = 0;
	std::vector<idx_t> part = partition_graph_metis(num_clusters, xadj, adjncy, adjwgt,
													vwgt,
													num_micronodes);

	if (part.empty()) {
		throw std::runtime_error("Exact-size partitioning failed!");
	}

	// Build MicroNode structures from partition
	std::vector<MicroNode> micronodes = build_micronodes_from_partition(mesh, part);

	return micronodes;
}





} // namespace nx
