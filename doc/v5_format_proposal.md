# NXS5 Format Proposal

## Header

The 12-byte prefix contains:

| Size | Field |
|---:|---|
| 4 bytes | Magic: `nxs\n` |
| 2 bytes | Major version |
| 2 bytes | Minor version |
| 4 bytes | JSON header length |

The JSON header follows the prefix and is padded to a 4-byte boundary.

## JSON header

The JSON contains:

* `nvert`, `nface`, `n_macronodes`, `n_macroedges`, `n_micronodes`,
  `n_microedges`
* `n_macronodes` includes the final sentinel record; `n_micronodes` counts
  addressable micronodes, and the edge counts exclude sentinels
* Mesh signature: face and vertex components and their types
* Face indices use three unsigned 16-bit components; each geometry block can
  address up to 65,536 local vertices
* Texture encoding and ordered texture slots
* Material definitions
* Optional user metadata

### Texture metadata

`texture_format` is one string for all macronode textures:

| Value | Encoding |
|---|---|
| `jpeg` | JPEG |
| `png` | PNG |
| `webp` | WebP |
| `none` | No macronode textures |

The current exporter supports JPEG, PNG, and WebP. It writes `none` when the
mesh has no textures. `texture_slots` is an ordered array of texture roles;
the current role names are `base_color`, `metallic_roughness`, `specular`,
`normal`, `occlusion`, and `emissive`. Its order defines the order of the
size-prefixed texture images in every macronode payload. Each image is an
encoded RGB image; its dimensions are stored in that macronode's record.
With `texture_format: "none"`, `texture_slots` is empty.

### Materials

`materials` is an array of material objects. The current exporter writes these
fields:

| Field | Type | Meaning |
|---|---|---|
| `name` | string | Material name |
| `type` | string: `pbr` or `phong` | Shading model |
| `base_color_factor` | 4 numbers | RGBA base color / diffuse factor |
| `base_color_texture` | string | Base-color texture reference |
| `metallic_factor` | number | PBR metallic factor |
| `roughness_factor` | number | PBR roughness factor |
| `metallic_roughness_texture` | string | Metallic-roughness texture reference |
| `specular_factor` | 3 numbers | Phong specular color |
| `specular_texture` | string | Specular texture reference |
| `shininess` | number | Phong shininess |
| `normal_texture` | string | Normal-map texture reference |
| `normal_scale` | number | Normal-map scale |
| `occlusion_texture` | string | Occlusion texture reference |
| `occlusion_strength` | number | Occlusion strength |
| `emissive_factor` | 3 numbers | Emissive RGB factor |
| `emissive_texture` | string | Emissive texture reference |
| `double_sided` | boolean | Whether the material is double-sided |
| `texture_ids` | 6 integers | Builder texture IDs in canonical slot order; `-1` means absent |

The canonical `texture_ids` order is `base_color`, `metallic_roughness`,
`specular`, `normal`, `occlusion`, `emissive`. This is distinct from
`texture_slots`, which lists only the texture roles stored in macronode
payloads and controls their serialized order.

## Macronode DAG

The binary macronode and macroedge tables follow the JSON header. A 60-byte
macronode record contains byte offset and size, vertex and face counts, error,
bounding sphere, tight radius, first macroedge, first micronode, and texture
width and height. The `Macronode` record is defined in `dag.h` and omits the
normal cone. The table ends with a fake macronode whose `first_macroedge` and
`first_micronode` give the exclusive ends of the final ranges. Macroedge
records are 8 bytes: target node and cumulative triangle end. Texture data
belongs to the macronode, so edges do not carry texture references. Within
each macronode, edges are ordered by target ID and adjacent edges to the same
target are merged.

## Macronode data

Macronode payloads follow the DAG tables. Each macronode payload contains, in
order:

1. A 32-bit geometry byte size, followed by one shared macronode geometry. Its
   triangles are ordered by destination macronode, then by serialized
   micronode, then by cluster within each micronode.
2. A 32-bit micronode-DAG byte size, followed by one 24-byte record per
   micronode, a fake sentinel record, and the local edge table. A record
   contains error, bounding sphere, and first edge. The sentinel's `first_edge`
   gives the exclusive end of the final micronode's edge range. In version 5.1,
   each 12-byte edge contains a global target micronode ID and explicit
   `[first_triangle, end_triangle)` offsets in the shared macronode geometry.
   A micronode may have multiple edges for disjoint geometry spans.
3. Each macronode texture, preceded by a 32-bit byte size.

Macroedge and micronode-edge triangle ranges refer to the same shared
macronode index buffer. Micronode IDs are contiguous within each macronode;
the macronode's `first_micronode` and the next record determine the range. The
local micronode sentinel is not included in `n_micronodes`. Micronode edge
targets use the globally assigned serialized micronode IDs. Version 5.0
micronode edges use the legacy 8-byte target and cumulative triangle-end
record; version 5.1 uses explicit spans.
The JSON texture-slot list gives the count and order of each macronode's
size-prefixed textures.
