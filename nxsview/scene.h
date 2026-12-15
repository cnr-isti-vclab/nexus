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
#ifndef NX_SCENE_H
#define NX_SCENE_H

#include "controller.h"
#include <QStringList>
#include "../src/core/mesh_types.h"
#include "nexus3d.h"

#include <memory>

namespace nx {
class GLNexus;
class Controller;
}

class Scene {
public:
	class Node {
	public:
		nx::GLNexus *nexus = nullptr;
		std::shared_ptr<nx::Nexus3D> nexus3d;
		nx::Matrix4f transform;
		bool inited;

		Node(nx::GLNexus *in): nexus(in), transform(nx::Matrix4f::identity()), inited(false) {}
		Node(std::shared_ptr<nx::Nexus3D> in):
			nexus3d(std::move(in)), transform(nx::Matrix4f::identity()), inited(false) {}
		nx::NexusData *data() const {
			return nexus3d ? static_cast<nx::NexusData *>(nexus3d.get()) : nexus;
		}
	};
	std::vector<nx::GLNexus *> models;
	std::vector<std::shared_ptr<nx::Nexus3D>> nexusModels;
	std::vector<Node> nodes;
	nx::Controller controller;
	bool autopositioning;

	Scene(): autopositioning(false) {}
	~Scene();
	bool load(QStringList input, int instances, bool loadWithoutController = false,
	          bool loadNexusModels = false);
	void update();
};

#endif // NX_SCENE_H
