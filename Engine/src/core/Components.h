#pragma once
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <entt/entt.hpp>

#include <array>
#include <memory>
#include <string>

#include "Model.h"
#include "Camera.h"
#include "Material.h"
#include "../anim/AnimationStateMachine.h"

using namespace MyCoreEngine;

struct Name {
	// std::string so the editor can edit it and serialization can round-trip it
	std::string value = "Entity";
};

// Makes an entity a game camera: the editor's Game view and the standalone
// player render from a camera entity's world transform (position/orientation
// come from the Transform, hierarchy included — a camera can be parented to
// anything). The identity orientation looks down -Z, matching the engine
// camera convention.
//
// WHICH camera renders is Cinemachine-style: the CameraDirector picks the
// highest-priority enabled camera each frame and blends between cameras when
// the winner changes — raise a camera's priority (or enable it) to cut/blend
// to it from gameplay code. See CameraDirector.h.
struct CameraComponent {
	float fovDeg = 60.0f;    // vertical field of view
	float nearClip = 0.1f;   // > 0; keep as large as the scene allows (depth precision)
	float farClip = 1000.0f; // > nearClip
	// Selection: highest priority among enabled cameras wins (ties: lowest
	// entity index). Disabled cameras are never selected.
	int  priority = 0;
	bool enabled = true;
	// Appended (ROADMAP M3.2g, ADR-019 D4): how this camera projects. The fight
	// camera is orthographic so the box overlay and the fist agree off the
	// z = 0 plane; every scene authored before this is perspective, which is
	// what a file without the key loads as. orthoHalfHeight is world units
	// from the view centre to the top edge; the width follows the viewport.
	CameraProjection projection = CameraProjection::Perspective;
	float orthoHalfHeight = 10.0f; // > 0
};

// A local light source. The scene's DIRECTIONAL light (the sun) is scene-level
// state, not a component, because it is the one light that casts the cascaded
// shadow maps — see Scene::LightDir(). These are additional, unshadowed lights
// placed in the world by an entity's Transform.
enum class LightType {
	Point = 0, // radiates in every direction from the entity's position
	Spot = 1   // cone aimed down the entity's -Z axis, like a camera
};

struct LightComponent {
	LightType type = LightType::Point;
	glm::vec3 color{ 1.0f };
	// Radiant power. Punctual lights fall off with distance, so this is much
	// larger than the sun's intensity for a comparable look.
	float intensity = 10.0f;
	// Distance at which the light reaches exactly zero. Also the culling
	// bound — a fragment further than this is skipped outright.
	float range = 15.0f;
	// Spot cone, in degrees from the aim axis. Between inner and outer the
	// light falls off smoothly; outer is clamped to be >= inner on use.
	float innerAngleDeg = 20.0f;
	float outerAngleDeg = 30.0f;
	bool  enabled = true;
};

// Smallest legal far plane for a given near plane. The relative term
// matters: a plain absolute epsilon is absorbed by float rounding above
// ~32k (ULP(50000) ≈ 0.004 > 1e-3), which would let near == far reach
// glm::perspective as a division by zero — NaN projection, silent black
// render. Every place that enforces near < far must use this.
inline float MinFarClipFor(float nearClip) {
	return std::max(nearClip + 1e-3f, nearClip * 1.0001f);
}

// Transform hierarchy (P2-8): an entity with a Parent treats its Transform
// as LOCAL to that parent — Scene::UpdateTransforms resolves worldMatrix =
// parentWorld * localTRS root-down every frame. No Parent (or a dangling
// one) means the entity is a root and local == world. The single Parent
// link is the only source of truth; children lists are derived where needed.
struct Parent {
	entt::entity value = entt::null;
};

struct ModelComponent {
	std::shared_ptr<MyCoreEngine::Model> model; // shared handle to GPU-ready model
};

// Map "material slot index" -> override MaterialHandle
struct MaterialOverrides {
	std::unordered_map<size_t, MyCoreEngine::MaterialHandle> byIndex;
};

// THE POSE A SKINNED ENTITY WEARS THIS FRAME (ROADMAP M3.2f; ADR-019 D3, D9).
//
// DERIVED, NEVER AUTHORED, NEVER SAVED. The presentation writes it from
// GameState every rendered frame (cse::game::SelectPose -> the clip -> a
// SamplePalette call), the renderer reads it for the draw, SceneSerializer
// never writes it, and the Inspector shows it read-only with a debug-only
// scrub in edit mode. That is the whole of ARCHITECTURE.md D1 for skinning:
// the registry is derived from the simulation each frame and never read
// back, so a rollback that rewinds the state rewinds the pose for free and
// there is no second copy of "where the fighter is" to disagree with the
// first. An entity whose pose is not `valid` draws in its rest pose.
struct SkinnedPose {
	std::vector<glm::mat4> palette;   // one per joint, parent-first: world * inverseBind
	bool valid = false;
};

struct Transform {
    // position/rotation/scale are LOCAL when the entity has a Parent,
    // world-space otherwise. modelMatrix is always the WORLD matrix
    // (renderer/picking/culling consume it directly).
    glm::vec3 position{ 0.0f, 0.0f, 0.0f };
    glm::vec3 rotation{ 0.0f, 0.0f, 0.0f }; // Euler angles in degrees (Y*X*Z)
    glm::vec3 scale{ 1.0f, 1.0f, 1.0f };
    glm::mat4 modelMatrix{ 1.0f };
    bool dirty = true;

    // Local TRS from position/rotation/scale (rotation applied Y*X*Z).
    glm::mat4 localMatrix() const {
        glm::mat4 t = glm::translate(glm::mat4(1.0f), position);
        glm::mat4 rx = glm::rotate(glm::mat4(1.0f), glm::radians(rotation.x), glm::vec3(1, 0, 0));
        glm::mat4 ry = glm::rotate(glm::mat4(1.0f), glm::radians(rotation.y), glm::vec3(0, 1, 0));
        glm::mat4 rz = glm::rotate(glm::mat4(1.0f), glm::radians(rotation.z), glm::vec3(0, 0, 1));
        glm::mat4 r = ry * rx * rz;
        glm::mat4 s = glm::scale(glm::mat4(1.0f), scale);
        return t * r * s;
    }

    // Root-entity refresh (no parent): world == local.
    void updateMatrix() {
        modelMatrix = localMatrix();
        dirty = false;
    }

	glm::vec3 getRight() const
	{
		return modelMatrix[0];
	}


	glm::vec3 getUp() const
	{
		return modelMatrix[1];
	}

	glm::vec3 getBackward() const
	{
		return modelMatrix[2];
	}

	glm::vec3 getForward() const
	{
		return -modelMatrix[2];
	}

	glm::vec3 getGlobalScale() const
	{
		return { glm::length(getRight()), glm::length(getUp()), glm::length(getBackward()) };
	}
};



struct Plane
{
	glm::vec3 normal = { 0.f, 1.f, 0.f }; // unit vector
	float     distance = 0.f;        // Distance with origin

	Plane() = default;

	Plane(const glm::vec3& p1, const glm::vec3& norm)
		: normal(glm::normalize(norm)),
		distance(glm::dot(normal, p1))
	{
	}

	float getSignedDistanceToPlane(const glm::vec3& point) const
	{
		return glm::dot(normal, point) - distance;
	}
};

struct Frustum
{
	Plane topFace;
	Plane bottomFace;

	Plane rightFace;
	Plane leftFace;

	Plane farFace;
	Plane nearFace;
};

struct BoundingVolume
{
	virtual bool isOnFrustum(const Frustum& camFrustum, const Transform& transform) const = 0;

	virtual bool isOnOrForwardPlane(const Plane& plane) const = 0;

	bool isOnFrustum(const Frustum& camFrustum) const
	{
		return (isOnOrForwardPlane(camFrustum.leftFace) &&
			isOnOrForwardPlane(camFrustum.rightFace) &&
			isOnOrForwardPlane(camFrustum.topFace) &&
			isOnOrForwardPlane(camFrustum.bottomFace) &&
			isOnOrForwardPlane(camFrustum.nearFace) &&
			isOnOrForwardPlane(camFrustum.farFace));
	};
};

struct Sphere : public BoundingVolume
{
	glm::vec3 center{ 0.f, 0.f, 0.f };
	float radius{ 0.f };

	Sphere(const glm::vec3& inCenter, float inRadius)
		: BoundingVolume{}, center{ inCenter }, radius{ inRadius }
	{
	}

	bool isOnOrForwardPlane(const Plane& plane) const final
	{
		return plane.getSignedDistanceToPlane(center) > -radius;
	}

	bool isOnFrustum(const Frustum& camFrustum, const Transform& transform) const final
	{
		//Get global scale thanks to our transform
		const glm::vec3 globalScale = transform.getGlobalScale();

		//Get our global center with process it with the global model matrix of our transform
		const glm::vec3 globalCenter{ transform.modelMatrix * glm::vec4(center, 1.f) };

		//To wrap correctly our shape, we need the maximum scale scalar.
		const float maxScale = std::max(std::max(globalScale.x, globalScale.y), globalScale.z);

		//Max scale is assuming for the diameter. So, we need the half to apply it to our radius
		Sphere globalSphere(globalCenter, radius * (maxScale * 0.5f));

		//Check Firstly the result that have the most chance to failure to avoid to call all functions.
		return (globalSphere.isOnOrForwardPlane(camFrustum.leftFace) &&
			globalSphere.isOnOrForwardPlane(camFrustum.rightFace) &&
			globalSphere.isOnOrForwardPlane(camFrustum.farFace) &&
			globalSphere.isOnOrForwardPlane(camFrustum.nearFace) &&
			globalSphere.isOnOrForwardPlane(camFrustum.topFace) &&
			globalSphere.isOnOrForwardPlane(camFrustum.bottomFace));
	};
};

struct SquareAABB : public BoundingVolume
{
	glm::vec3 center{ 0.f, 0.f, 0.f };
	float extent{ 0.f };

	SquareAABB(const glm::vec3& inCenter, float inExtent)
		: BoundingVolume{}, center{ inCenter }, extent{ inExtent }
	{
	}

	bool isOnOrForwardPlane(const Plane& plane) const final
	{
		// Compute the projection interval radius of b onto L(t) = b.c + t * p.n
		const float r = extent * (std::abs(plane.normal.x) + std::abs(plane.normal.y) + std::abs(plane.normal.z));
		return -r <= plane.getSignedDistanceToPlane(center);
	}

	bool isOnFrustum(const Frustum& camFrustum, const Transform& transform) const final
	{
		//Get global scale thanks to our transform
		const glm::vec3 globalCenter{ transform.modelMatrix * glm::vec4(center, 1.f) };

		// Scaled orientation
		const glm::vec3 right = transform.getRight() * extent;
		const glm::vec3 up = transform.getUp() * extent;
		const glm::vec3 forward = transform.getForward() * extent;

		const float newIi = std::abs(glm::dot(glm::vec3{ 1.f, 0.f, 0.f }, right)) +
			std::abs(glm::dot(glm::vec3{ 1.f, 0.f, 0.f }, up)) +
			std::abs(glm::dot(glm::vec3{ 1.f, 0.f, 0.f }, forward));

		const float newIj = std::abs(glm::dot(glm::vec3{ 0.f, 1.f, 0.f }, right)) +
			std::abs(glm::dot(glm::vec3{ 0.f, 1.f, 0.f }, up)) +
			std::abs(glm::dot(glm::vec3{ 0.f, 1.f, 0.f }, forward));

		const float newIk = std::abs(glm::dot(glm::vec3{ 0.f, 0.f, 1.f }, right)) +
			std::abs(glm::dot(glm::vec3{ 0.f, 0.f, 1.f }, up)) +
			std::abs(glm::dot(glm::vec3{ 0.f, 0.f, 1.f }, forward));

		const SquareAABB globalAABB(globalCenter, std::max(std::max(newIi, newIj), newIk));

		return (globalAABB.isOnOrForwardPlane(camFrustum.leftFace) &&
			globalAABB.isOnOrForwardPlane(camFrustum.rightFace) &&
			globalAABB.isOnOrForwardPlane(camFrustum.topFace) &&
			globalAABB.isOnOrForwardPlane(camFrustum.bottomFace) &&
			globalAABB.isOnOrForwardPlane(camFrustum.nearFace) &&
			globalAABB.isOnOrForwardPlane(camFrustum.farFace));
	};
};
struct AABB : public BoundingVolume
{
	glm::vec3 center{ 0.f, 0.f, 0.f };
	glm::vec3 extents{ 0.f, 0.f, 0.f };
	glm::vec3 min{ 0.f, 0.f, 0.f };
	glm::vec3 max{ 0.f, 0.f, 0.f };

	AABB(const glm::vec3& min, const glm::vec3& max)
		: BoundingVolume{}, center{ (max + min) * 0.5f }, extents{ max.x - center.x, max.y - center.y, max.z - center.z }, min{ min }, max{ max }
	{
	}

	AABB(const glm::vec3& inCenter, float iI, float iJ, float iK)
		: BoundingVolume{}, center{ inCenter }, extents{ iI, iJ, iK }
	{
	}

	std::array<glm::vec3, 8> getVertice() const
	{
		std::array<glm::vec3, 8> vertice;
		vertice[0] = { center.x - extents.x, center.y - extents.y, center.z - extents.z };
		vertice[1] = { center.x + extents.x, center.y - extents.y, center.z - extents.z };
		vertice[2] = { center.x - extents.x, center.y + extents.y, center.z - extents.z };
		vertice[3] = { center.x + extents.x, center.y + extents.y, center.z - extents.z };
		vertice[4] = { center.x - extents.x, center.y - extents.y, center.z + extents.z };
		vertice[5] = { center.x + extents.x, center.y - extents.y, center.z + extents.z };
		vertice[6] = { center.x - extents.x, center.y + extents.y, center.z + extents.z };
		vertice[7] = { center.x + extents.x, center.y + extents.y, center.z + extents.z };
		return vertice;
	}

	//see https://gdbooks.gitbooks.io/3dcollisions/content/Chapter2/static_aabb_plane.html
	bool isOnOrForwardPlane(const Plane& plane) const final
	{
		// Compute the projection interval radius of b onto L(t) = b.c + t * p.n
		const float r = extents.x * std::abs(plane.normal.x) + extents.y * std::abs(plane.normal.y) +
			extents.z * std::abs(plane.normal.z);

		return -r <= plane.getSignedDistanceToPlane(center);
	}

	bool isOnFrustum(const Frustum& camFrustum, const Transform& transform) const final
	{
		//Get global scale thanks to our transform
		const glm::vec3 globalCenter{ transform.modelMatrix * glm::vec4(center, 1.f) };

		// Scaled orientation
		const glm::vec3 right = transform.getRight() * extents.x;
		const glm::vec3 up = transform.getUp() * extents.y;
		const glm::vec3 forward = transform.getForward() * extents.z;

		const float newIi = std::abs(glm::dot(glm::vec3{ 1.f, 0.f, 0.f }, right)) +
			std::abs(glm::dot(glm::vec3{ 1.f, 0.f, 0.f }, up)) +
			std::abs(glm::dot(glm::vec3{ 1.f, 0.f, 0.f }, forward));

		const float newIj = std::abs(glm::dot(glm::vec3{ 0.f, 1.f, 0.f }, right)) +
			std::abs(glm::dot(glm::vec3{ 0.f, 1.f, 0.f }, up)) +
			std::abs(glm::dot(glm::vec3{ 0.f, 1.f, 0.f }, forward));

		const float newIk = std::abs(glm::dot(glm::vec3{ 0.f, 0.f, 1.f }, right)) +
			std::abs(glm::dot(glm::vec3{ 0.f, 0.f, 1.f }, up)) +
			std::abs(glm::dot(glm::vec3{ 0.f, 0.f, 1.f }, forward));

		const AABB globalAABB(globalCenter, newIi, newIj, newIk);

		return (globalAABB.isOnOrForwardPlane(camFrustum.leftFace) &&
			globalAABB.isOnOrForwardPlane(camFrustum.rightFace) &&
			globalAABB.isOnOrForwardPlane(camFrustum.topFace) &&
			globalAABB.isOnOrForwardPlane(camFrustum.bottomFace) &&
			globalAABB.isOnOrForwardPlane(camFrustum.nearFace) &&
			globalAABB.isOnOrForwardPlane(camFrustum.farFace));
	};


};


inline Frustum createFrustumFromCamera(const Camera& cam, float aspect, float fovY, float zNear, float zFar)
{
	Frustum     frustum;
	const glm::vec3 frontMultFar = zFar * cam.Front;
	frustum.nearFace = { cam.Position + zNear * cam.Front, cam.Front };
	frustum.farFace = { cam.Position + frontMultFar, -cam.Front };

	if (cam.Projection == CameraProjection::Orthographic) {
		// A parallel box (M3.2g): the side planes run along Front, offset by
		// the half-extents the ortho matrix draws, normals pointing in. A
		// perspective frustum's side planes all pass through the eye; these
		// do not, which is exactly what makes a wide-and-near object visible
		// and a wide-and-far one culled under this camera.
		const float halfH = std::max(cam.OrthoHalfHeight, 1e-3f);
		const float halfW = halfH * aspect;
		frustum.rightFace  = { cam.Position + cam.Right * halfW, -cam.Right };
		frustum.leftFace   = { cam.Position - cam.Right * halfW,  cam.Right };
		frustum.topFace    = { cam.Position + cam.Up * halfH,    -cam.Up };
		frustum.bottomFace = { cam.Position - cam.Up * halfH,     cam.Up };
		return frustum;
	}

	const float halfVSide = zFar * tanf(fovY * .5f);
	const float halfHSide = halfVSide * aspect;
	frustum.rightFace = { cam.Position, glm::cross(frontMultFar - cam.Right * halfHSide, cam.Up) };
	frustum.leftFace = { cam.Position, glm::cross(cam.Up, frontMultFar + cam.Right * halfHSide) };
	frustum.topFace = { cam.Position, glm::cross(cam.Right, frontMultFar - cam.Up * halfVSide) };
	frustum.bottomFace = { cam.Position, glm::cross(frontMultFar + cam.Up * halfVSide, cam.Right) };
	return frustum;
}

inline AABB generateAABB(const Model& model)
{
	// A skinned model's box is the one every pose of every clip stays inside
	// (ModelCPUData::poseBounds, ROADMAP M3.2d/f), never the rest mesh's:
	// culling reads this box, and a limb posed outside the rest box would
	// otherwise vanish the frame it extends.
	if (model.IsSkinned() && model.GetPoseBounds().valid)
		return AABB(model.GetPoseBounds().min, model.GetPoseBounds().max);

	glm::vec3 minAABB = glm::vec3(std::numeric_limits<float>::max());
	// lowest(), not min(): min() is the smallest POSITIVE float, which breaks
	// the max-reduction for meshes whose vertices are all negative on an axis
	glm::vec3 maxAABB = glm::vec3(std::numeric_limits<float>::lowest());
	for (auto&& mesh : model.Meshes())
	{
		for (auto&& vertex : mesh.Vertices())
		{
			minAABB.x = std::min(minAABB.x, vertex.Position.x);
			minAABB.y = std::min(minAABB.y, vertex.Position.y);
			minAABB.z = std::min(minAABB.z, vertex.Position.z);

			maxAABB.x = std::max(maxAABB.x, vertex.Position.x);
			maxAABB.y = std::max(maxAABB.y, vertex.Position.y);
			maxAABB.z = std::max(maxAABB.z, vertex.Position.z);
		}
	}
	return AABB(minAABB, maxAABB);
}

inline Sphere generateSphereBV(const Model& model)
{
	glm::vec3 minAABB = glm::vec3(std::numeric_limits<float>::max());
	glm::vec3 maxAABB = glm::vec3(std::numeric_limits<float>::lowest());
	for (auto&& mesh : model.Meshes())
	{
		for (auto&& vertex : mesh.Vertices())
		{
			minAABB.x = std::min(minAABB.x, vertex.Position.x);
			minAABB.y = std::min(minAABB.y, vertex.Position.y);
			minAABB.z = std::min(minAABB.z, vertex.Position.z);

			maxAABB.x = std::max(maxAABB.x, vertex.Position.x);
			maxAABB.y = std::max(maxAABB.y, vertex.Position.y);
			maxAABB.z = std::max(maxAABB.z, vertex.Position.z);
		}
	}

	// radius = half the diagonal; the full diagonal made spheres ~2x too big
	return Sphere((maxAABB + minAABB) * 0.5f, glm::length(maxAABB - minAABB) * 0.5f);
}
