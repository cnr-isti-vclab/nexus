
#ifndef NX_NODEMESH_H
#define NX_NODEMESH_H

#include "mesh_types.h"
#include "material.h"
#include <unordered_map>

namespace nx {

// NodeMesh is used by nxsbuild as a temporary mesh when merging micronode
// clusters for simplification and texture reparameterization, then splitting
// or updating them; the IOBJ exporter also uses it to write meshes and textures.

struct NodeMesh {
	std::vector<Vector3f> positions;
	std::vector<Rgba8>    colors;
	std::vector<Vector3f> normals;
	std::vector<Vector2f> texcoords;

	std::vector<Wedge>    wedges;
	std::vector<Triangle> triangles;
	std::vector<Index>    boundary_vertices;          // Vertices on micronode boundary

	std::unordered_map<Index, Index> position_map;    // original position -> merged position
	std::vector<Index>               position_remap;  //merged_position -> original position

	std::vector<Index> material_ids;                  // Optional (size 0 if single/no material)
	Index parent_micronode_id;

	TileMap tilemap; //material. just one

	static float meshError(const NodeMesh& mesh);
};

}

#endif //NX_NODEMESH_H
