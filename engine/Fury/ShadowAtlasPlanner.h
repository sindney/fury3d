#ifndef _FURY_SHADOW_ATLAS_PLANNER_H_
#define _FURY_SHADOW_ATLAS_PLANNER_H_

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "Fury/Macros.h"

namespace fury
{
	enum class ShadowTileKind : unsigned int
	{
		POINT = 0,
		SPOT
	};

	// One budgeted light's tile request for a frame.
	struct ShadowTileRequest
	{
		std::uint64_t key = 0;          // light node key

		ShadowTileKind kind = ShadowTileKind::POINT;

		// 0..2, from the light's clamped projected radius in pixels.
		int tier = 0;

		// Ranking score; higher ranks first.
		float score = 0.0f;

		// Light shadow state (transform, radius, cone).
		std::uint64_t stateHash = 0;

		// Caster set (node keys, world matrices, meshes, instanced versions).
		std::uint64_t casterHash = 0;

		bool skinnedCaster = false;
	};

	// A light's region in the atlas. The rect is the expanded region: every
	// sampled tile plus its gutter. A point light's six faces form a 3x2
	// grid of expanded face tiles.
	struct ShadowTile
	{
		static constexpr int kGutter = 2;

		static constexpr int kMaxTier = 2;

		std::uint64_t key = 0;

		ShadowTileKind kind = ShadowTileKind::POINT;

		int tier = 0;

		int x = 0;

		int y = 0;

		int width = 0;

		int height = 0;

		std::uint64_t lastRenderedFrame = 0;

		bool refresh = false;

		// Sampled tile edge: the point face edge or the spot tile edge.
		static int FaceSize(ShadowTileKind kind, int tier)
		{
			const int clamped = tier < 0 ? 0 : (tier > kMaxTier ? kMaxTier : tier);
			return (kind == ShadowTileKind::POINT ? 512 : 1024) >> clamped;
		}

		static int FaceCount(ShadowTileKind kind)
		{
			return kind == ShadowTileKind::POINT ? 6 : 1;
		}

		// Expanded rect offset of face i within the tile.
		static int FaceX(ShadowTileKind kind, int tier, int face)
		{
			return (face % 3) * (FaceSize(kind, tier) + 2 * kGutter);
		}

		static int FaceY(ShadowTileKind kind, int tier, int face)
		{
			return (face / 3) * (FaceSize(kind, tier) + 2 * kGutter);
		}

		// Sampled tile origin of face i in atlas texels.
		int SampledX(int face) const
		{
			return x + FaceX(kind, tier, face) + kGutter;
		}

		int SampledY(int face) const
		{
			return y + FaceY(kind, tier, face) + kGutter;
		}

		int SampledSize() const
		{
			return FaceSize(kind, tier);
		}
	};

	// Game-thread tile allocator for the local-light shadow atlas. It keeps
	// a light's rect while the light stays budgeted at the same tier, packs
	// new or re-tiered requests by shelves, and degrades tiers, repacks, then
	// drops the lowest-ranked light when the set does not fit.
	class FURY_API ShadowAtlasPlanner
	{
	public:

		// Frames a released tile stays reserved before its rect is reusable.
		static constexpr int kReleaseGraceFrames = 3;

		ShadowAtlasPlanner();

		// Tier from the clamped projected radius in pixels.
		static int TierForPixelRadius(float pixels, float viewportHeight);

		static int ExpandedWidth(ShadowTileKind kind, int tier);

		static int ExpandedHeight(ShadowTileKind kind, int tier);

		// Drops every tile; a new atlas size invalidates all rects.
		void Reset(int atlasSize);

		// Once per frame. `requests` are the budgeted lights in rank order
		// (highest score first).
		void Update(const std::vector<ShadowTileRequest> &requests, std::uint64_t frameIndex, int updateInterval);

		int GetAtlasSize() const { return m_AtlasSize; }

		// Tiles of this frame's budgeted lights, in request order.
		const std::vector<ShadowTile> &GetTiles() const { return m_Tiles; }

		const ShadowTile *Find(std::uint64_t key) const;

		// Budgeted lights that got no tile this frame (the atlas is full).
		const std::vector<std::uint64_t> &GetDropped() const { return m_Dropped; }

		int GetRefreshedCount() const { return m_RefreshedCount; }

	private:

		struct Rect
		{
			int x = 0;

			int y = 0;

			int width = 0;

			int height = 0;
		};

		struct Item
		{
			const ShadowTileRequest *request;

			int tier;
		};

		struct Entry
		{
			ShadowTile tile;

			std::uint64_t stateHash = 0;

			std::uint64_t casterHash = 0;

			bool fresh = true;
		};

		struct Released
		{
			Rect rect;

			std::uint64_t frame = 0;
		};

		static void Subtract(std::vector<Rect> &freeList, const Rect &obstacle);

		static bool Fits(const std::vector<Rect> &freeList, ShadowTileKind kind, int tier);

		// One shelf's items: the subset that fits the shelf height and uses
		// the most of its width, later items first on equal-width ties.
		static std::vector<std::size_t> ChooseShelf(const std::vector<Item> &items, const std::vector<bool> &available,
			int width, int height);

		// Fills the free rects with shelves of items, tallest first. On
		// success `out` holds the tiles and `freeList` the remaining free
		// space.
		static bool ShelfPack(std::vector<Rect> &freeList, const std::vector<Item> &items, std::vector<ShadowTile> &out);

		// Places every item into `freeList`; items that do not fit are
		// degraded a tier at a time.
		static bool TryPlace(std::vector<Rect> &freeList, std::vector<Item> items, std::vector<ShadowTile> &out);

		std::vector<Rect> FullFreeList() const;

		int m_AtlasSize = 4096;

		std::vector<Rect> m_Free;

		std::unordered_map<std::uint64_t, Entry> m_Active;

		std::vector<Released> m_Released;

		std::vector<ShadowTile> m_Tiles;

		std::vector<std::uint64_t> m_Dropped;

		int m_RefreshedCount = 0;
	};
}

#endif // _FURY_SHADOW_ATLAS_PLANNER_H_
