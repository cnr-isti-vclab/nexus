#ifndef NX_MICRO_CLUSTERING_H
#define NX_MICRO_CLUSTERING_H

#include <vector>
#include "mesh_types.h"

namespace nx {

class MappedMesh;

// Build micronodes from clusters using METIS graph partitioning. The cluster
// graph is aggregated from triangle adjacency with inverse-center-distance weights.
//
// mesh: MappedMesh with clusters already computed
// clusters_per_micronode: Target number of clusters per micronode
// faces_per_cluster: Target triangle count per cluster, used to derive the triangle budget
//
// Returns a vector of MicroNode structures representing the partitions.
std::vector<MicroNode> create_micronodes_metis(MappedMesh& mesh,
											   std::size_t clusters_per_micronode,
											   std::size_t faces_per_cluster);



} // namespace nx

#endif // NX_MICRO_CLUSTERING_H
