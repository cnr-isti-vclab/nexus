/*
Nexus

Copyright(C) 2012 - Federico Ponchio
ISTI - Italian National Research Council - Visual Computing Lab

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License (http://www.gnu.org/licenses/gpl.txt)
for more details.
*/
#ifndef NX_DAG_H
#define NX_DAG_H
#include <cstring>

#ifdef _MSC_VER

typedef __int16 int16_t;
typedef unsigned __int16 uint16_t;
typedef __int32 int32_t;
typedef unsigned __int32 uint32_t;
typedef __int64 int64_t;
typedef unsigned __int64 uint64_t;

#else
#include <stdint.h>
#endif

#include "mesh_types.h"
#include "cone.h"
#include "signature.h"

namespace nx {

#define NEXUS_PADDING 256
constexpr uint32_t NEXUS_FORMAT_VERSION = 4;
constexpr uint32_t NEXUS_FORMAT_MAGIC = 0x4E787334; // "Nxs4"
constexpr uint32_t NEXUS_LEGACY_FORMAT_VERSION = 2;
constexpr uint32_t NEXUS_PREVIOUS_FORMAT_VERSION = 3;
constexpr uint32_t NEXUS_PREVIOUS_FORMAT_MAGIC = 0x4E787333; // "Nxs3"
constexpr uint32_t NEXUS_LEGACY_MAGIC = 0x4E787320; // "Nxs "

struct Header {
	struct SerializedSignature {
		Attribute vertex_attributes[8];
		Attribute face_attributes[8];
		uint32_t flags;
	};

	struct Serialized {
		uint32_t magic;
		uint32_t version;
		uint64_t nvert;
		uint64_t nface;
		SerializedSignature signature;
		uint32_t n_nodes;
		uint32_t n_patches;
		uint32_t n_textures;
		Sphere sphere;
	};

	Header(): magic(NEXUS_FORMAT_MAGIC), version(NEXUS_FORMAT_VERSION), nvert(0), nface(0), n_nodes(0), n_patches(0), n_textures(0) {}
	uint32_t magic;
	uint32_t version;
	uint64_t nvert;            //total number of vertices (at full resolution)
	uint64_t nface;            //total number of faces
	Signature signature;
	uint32_t n_nodes;          //number of nodes in the dag
	uint32_t n_patches;        //number of links (patches) in the dag
	uint32_t n_textures;       //number of textures
	Sphere sphere;             //bounding sphere; same 16-byte on-disk layout

	static constexpr size_t serializedSize() { return sizeof(Serialized); }

	void serialize(char *buffer) const {
		Serialized disk{};
		disk.magic = magic;
		disk.version = version;
		disk.nvert = nvert;
		disk.nface = nface;
		for(unsigned int i = 0; i < 8; ++i) {
			disk.signature.vertex_attributes[i] = signature.vertex.attributes[i];
			disk.signature.face_attributes[i] = signature.face.attributes[i];
		}
		disk.signature.flags = signature.flags;
		disk.n_nodes = n_nodes;
		disk.n_patches = n_patches;
		disk.n_textures = n_textures;
		disk.sphere = sphere;
		std::memcpy(buffer, &disk, sizeof(disk));
	}

	void deserialize(const char *buffer) {
		Serialized disk;
		std::memcpy(&disk, buffer, sizeof(disk));
		magic = disk.magic;
		version = disk.version;
		nvert = disk.nvert;
		nface = disk.nface;
		for(unsigned int i = 0; i < 8; ++i) {
			signature.vertex.attributes[i] = disk.signature.vertex_attributes[i];
			signature.face.attributes[i] = disk.signature.face_attributes[i];
		}
		signature.vertex.computeLayout();
		signature.flags = disk.signature.flags;
		n_nodes = disk.n_nodes;
		n_patches = disk.n_patches;
		n_textures = disk.n_textures;
		sphere = disk.sphere;
	}
};

static_assert(sizeof(Header::SerializedSignature) == 36);
static_assert(sizeof(Header::Serialized) == 88);

struct Node {
	uint32_t offset;           //offset on disk (could be moved), granularity NEXUS_PADDING) //use the function
	uint16_t nvert;
	uint16_t nface;
	float error;
	nx::Cone3s cone;           //cone of normals
	Sphere sphere;             //saturated sphere (extraction)
	float tight_radius;        //tight sphere (frustum culling)
	uint32_t first_patch;      //index of the first patch in the array of patches.
	uint32_t last_patch() const { return (this + 1)->first_patch; } //this node is ALWAYS inside an array.
	Sphere tightSphere() const { return Sphere{sphere.Center(), tight_radius}; }

	uint64_t getBeginOffset() { return (uint64_t)offset * (uint64_t) NEXUS_PADDING; }
	uint64_t getEndOffset() { return (this+1)->getBeginOffset(); }
	uint64_t getSize() { return getEndOffset() - getBeginOffset(); }
};

struct Macronode {
	uint64_t offset = 0;
	uint32_t size = 0;
	uint32_t nvert = 0;
	uint32_t nface = 0;
	float error = 0.0f;
	Sphere sphere;
	float tight_radius = 0.0f;
	uint32_t first_macroedge = 0;
	uint32_t first_micronode = 0;
	uint32_t texture_width = 0;
	uint32_t texture_height = 0;
};

struct Patch {
	uint32_t node;             //destination node
	uint32_t triangle_offset;  //end of the triangles in the node triangle list. //begin from previous patch.
	uint32_t texture;          //NXS4 texture index; NXS5 edges use the owning node's texture
};

struct Texture {
	uint32_t offset;
	float matrix[16];
	Texture(): offset(-1) {
		for(int i = 0; i < 16; i++)
			matrix[i] = 0;
	}

	uint64_t getBeginOffset() { return (uint64_t)offset * (uint64_t) NEXUS_PADDING; }
	uint64_t getEndOffset() { return (this+1)->getBeginOffset(); }
	uint64_t getSize() { return getEndOffset() - getBeginOffset(); }
};

}//
#endif // NX_DAG_H
