# Nexus v4 Rewrite Roadmap

## Building

*   **Spatial clustering**: Change from kdtree triangle soup streaming to out-of-core streaming indexed mesh processing with wedge table.
*   **2 levels DAG**: 2-level clustering (cluster is the old 'patch', micronode is the old 'node', to create the second level dag, we have macronodes (where micronode are the patches), using the same algorithm.
*   **Textures**: Texture reparametrization per macro-node. Texture and geometry size in bins for easier GPU memory management.
*   **Materials**: Single object single brdf, just with the minimal common requirements (don't store textures unused)

## Rendering

*   **Targets**: WebGL and WebGPU.
*   **Buffers**: Single GPU vertex/index/texture buffer minimize number of draw calls.
*   **Control**: CPU macro DAG traversal controls what's in GPU (parent-children consistency).
*   **WebGL Strategy**: Traversal in CPU and draw calls.
*   **WebGPU Strategy**: Traversal in GPU at the micro level selects nodes, determine the index interval from the edges of the micro-dag, compact the indexes in a new index buffer, single draw call (per material).

## Streaming Processing 

We use a memory mapped mesh to store and proces the initial mesh.

* read the mesh and save into the MappedMesh list of files.
* spatial sort of the mesh
    * sort positions (merge sort + morton) and unigy.
    * remap and sort wedges
    * sort normals and textures
    * remap triangles, unify wedges
    * sort triangles
* compute adjacency (TODO: use merge sort and mapped halfedges, if needed)
* recompute normals

## Bilevel Clustering 

# Current monolevel construction:

1. **Initial micronodes**
   * Partition the input triangles into initial clusters using the selected
     clustering method (greedy or METIS), then reorder triangles and compute
     cluster bounds.
   * Split each initial cluster into smaller clusters and group those clusters
     into an initial micronode.
   * Group the initial micronodes into macronodes with METIS, targeting
     `macro_node_faces` triangles per macronode.
   * If textured, reparametrize each initial micronode: merge its clusters,
     reparametrize the mesh, rasterize a texture, and update wedges and
     texture coordinates.
   * TODO: move texture parametrization to macronode level.

2. **Each hierarchy iteration**
   * For every micronode on the current level, merge its clusters into a
     temporary mesh and simplify that mesh.
   * Split each simplified micronode into new clusters. This creates the
     geometry for the next level; the clusters are appended to the next mesh.
   * Recompute adjacency and normals for the next mesh.
   * Use METIS to group the new clusters into micronodes for the next level.
     The partition graph connects adjacent clusters and uses cluster sizes
     and center distances when weighting the partition.
   * Group those micronodes into macronodes with METIS, using the same target
     and aggregating the cached cluster adjacency.
   * If textured, reparametrize the new micronodes.
   * TODO: move texture parametrization to macronode level.

# Remaining second-level work

* Move texture reparameterization to macronode level and sort clusters for
  locality.
* Preserve the micronode membership and parent/child relationships needed to
  construct the resulting DAG.


## Export to nxs

# Current

# Bilevel

## 