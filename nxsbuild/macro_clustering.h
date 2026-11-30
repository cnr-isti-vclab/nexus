#ifndef NX_MACRO_CLUSTERING_H
#define NX_MACRO_CLUSTERING_H

#include "mesh_types.h"
#include <cstddef>
#include <vector>

namespace nx {

class MappedMesh;

// Group existing micronodes into macronodes using METIS. The target size is
// given in triangles; the weighted graph is aggregated from cached adjacency.
std::vector<MacroNode> create_macronodes_metis(
	MappedMesh& mesh,
	std::size_t faces_per_macronode);

void update_macronode_errors(
	std::vector<MacroNode>& macronodes,
	const std::vector<MicroNode>& micronodes);

} // namespace nx

#endif // NX_MACRO_CLUSTERING_H
