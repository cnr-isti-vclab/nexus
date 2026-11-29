#ifndef NX_MICRO_CLUSTERING_H
#define NX_MICRO_CLUSTERING_H

#include <vector>
#include "mesh_types.h"

namespace nx {

class MappedMesh;

// Build and cache weighted cluster adjacency in the mapped mesh if absent.
void ensure_cluster_adjacency(MappedMesh& mesh);

// Build micronodes from clusters using METIS graph partitioning. The cached
// cluster graph sums an inverse-center-distance contribution per shared edge.
//
// mesh: MappedMesh with clusters already computed
// clusters_per_micronode: Target number of clusters per micronode (default 8)
//
// Returns a vector of MicroNode structures representing the partitions.
std::vector<MicroNode> create_micronodes_metis(MappedMesh& mesh,
											   std::size_t clusters_per_micronode,
											   std::size_t faces_per_cluster);



} // namespace nx

#endif // NX_MICRO_CLUSTERING_H
