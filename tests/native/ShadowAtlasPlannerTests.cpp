#include "Fury/ShadowAtlasPlanner.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <vector>

namespace
{
	using namespace fury;

	int failures = 0;

	void Check(bool condition, const char *expression)
	{
		if (condition)
			return;
		std::cerr << "FAILED: " << expression << std::endl;
		++failures;
	}

#define CHECK(expression) Check((expression), #expression)

	ShadowTileRequest Request(std::uint64_t key, ShadowTileKind kind, int tier, float score)
	{
		ShadowTileRequest request;
		request.key = key;
		request.kind = kind;
		request.tier = tier;
		request.score = score;
		return request;
	}

	std::vector<ShadowTileRequest> Spots(std::uint64_t count, int tier)
	{
		std::vector<ShadowTileRequest> requests;
		for (std::uint64_t key = 1; key <= count; ++key)
			requests.push_back(Request(key, ShadowTileKind::SPOT, tier, static_cast<float>(count - key)));
		return requests;
	}

	bool Inside(const ShadowTile &tile, int atlas)
	{
		return tile.x >= 0 && tile.y >= 0 && tile.x + tile.width <= atlas && tile.y + tile.height <= atlas;
	}

	bool Overlap(const ShadowTile &a, const ShadowTile &b)
	{
		return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height;
	}

	// Sampled tiles of two lights are at least 2*G texels apart.
	bool SampledApart(const ShadowTile &a, const ShadowTile &b)
	{
		const int gap = 2 * ShadowTile::kGutter;
		for (int faceA = 0; faceA < ShadowTile::FaceCount(a.kind); ++faceA)
		{
			for (int faceB = 0; faceB < ShadowTile::FaceCount(b.kind); ++faceB)
			{
				const int sizeA = a.SampledSize();
				const int sizeB = b.SampledSize();
				const int ax = a.SampledX(faceA);
				const int ay = a.SampledY(faceA);
				const int bx = b.SampledX(faceB);
				const int by = b.SampledY(faceB);
				const bool apartX = ax + sizeA + gap <= bx || bx + sizeB + gap <= ax;
				const bool apartY = ay + sizeA + gap <= by || by + sizeB + gap <= ay;
				if (!apartX && !apartY)
					return false;
			}
		}
		return true;
	}

	bool LayoutValid(const ShadowAtlasPlanner &planner)
	{
		const std::vector<ShadowTile> &tiles = planner.GetTiles();
		bool valid = true;
		for (std::size_t i = 0; i < tiles.size(); ++i)
		{
			if (!Inside(tiles[i], planner.GetAtlasSize()))
			{
				std::cerr << "  tile " << tiles[i].key << " leaves the atlas" << std::endl;
				valid = false;
			}
			for (std::size_t j = i + 1; j < tiles.size(); ++j)
			{
				if (Overlap(tiles[i], tiles[j]) || !SampledApart(tiles[i], tiles[j]))
				{
					std::cerr << "  tiles " << tiles[i].key << " and " << tiles[j].key << " collide" << std::endl;
					valid = false;
				}
			}
		}
		return valid;
	}

	bool SameRect(const ShadowTile &a, const ShadowTile &b)
	{
		return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height && a.tier == b.tier;
	}

	bool Refreshes(const ShadowAtlasPlanner &planner, std::uint64_t key)
	{
		const ShadowTile *tile = planner.Find(key);
		return tile != nullptr && tile->refresh;
	}

	bool Contains(const std::vector<std::uint64_t> &keys, std::uint64_t key)
	{
		return std::find(keys.begin(), keys.end(), key) != keys.end();
	}
}

int main()
{
	// Tier sizes and the gutter.
	CHECK(ShadowTile::FaceSize(ShadowTileKind::POINT, 0) == 512);
	CHECK(ShadowTile::FaceSize(ShadowTileKind::POINT, 1) == 256);
	CHECK(ShadowTile::FaceSize(ShadowTileKind::POINT, 2) == 128);
	CHECK(ShadowTile::FaceSize(ShadowTileKind::SPOT, 0) == 1024);
	CHECK(ShadowTile::FaceSize(ShadowTileKind::SPOT, 1) == 512);
	CHECK(ShadowTile::FaceSize(ShadowTileKind::SPOT, 2) == 256);
	CHECK(ShadowAtlasPlanner::ExpandedWidth(ShadowTileKind::POINT, 0) == 3 * (512 + 4));
	CHECK(ShadowAtlasPlanner::ExpandedHeight(ShadowTileKind::POINT, 0) == 2 * (512 + 4));
	CHECK(ShadowAtlasPlanner::ExpandedWidth(ShadowTileKind::SPOT, 1) == 512 + 4);
	CHECK(ShadowAtlasPlanner::TierForPixelRadius(0.35f * 720.0f, 720.0f) == 0);
	CHECK(ShadowAtlasPlanner::TierForPixelRadius(0.10f * 720.0f, 720.0f) == 1);
	CHECK(ShadowAtlasPlanner::TierForPixelRadius(0.05f * 720.0f, 720.0f) == 2);

	// The default budget at tier 0 fits a 4096 atlas, and rects stay put.
	{
		ShadowAtlasPlanner planner;
		std::vector<ShadowTileRequest> requests;
		for (std::uint64_t key = 1; key <= 4; ++key)
			requests.push_back(Request(key, ShadowTileKind::POINT, 0, 100.0f - static_cast<float>(key)));
		for (std::uint64_t key = 5; key <= 8; ++key)
			requests.push_back(Request(key, ShadowTileKind::SPOT, 0, 100.0f - static_cast<float>(key)));
		planner.Update(requests, 1, 8);
		CHECK(planner.GetTiles().size() == std::size_t(8));
		CHECK(planner.GetDropped().empty());
		CHECK(planner.GetRefreshedCount() == 8);
		CHECK(LayoutValid(planner));
		for (const ShadowTile &tile : planner.GetTiles())
		{
			CHECK(tile.tier == 0);
			CHECK(tile.refresh);
			CHECK(tile.width == ShadowAtlasPlanner::ExpandedWidth(tile.kind, 0));
		}
		const ShadowTile *point = planner.Find(1);
		CHECK(point != nullptr && point->SampledX(0) == point->x + 2 && point->SampledX(5) == point->x + 2 * 516 + 2);
		CHECK(point != nullptr && point->SampledY(5) == point->y + 516 + 2);

		const std::vector<ShadowTile> first = planner.GetTiles();
		planner.Update(requests, 2, 8);
		CHECK(planner.GetRefreshedCount() == 0);
		CHECK(LayoutValid(planner));
		for (std::size_t i = 0; i < first.size(); ++i)
		{
			CHECK(SameRect(first[i], planner.GetTiles()[i]));
			CHECK(!planner.GetTiles()[i].refresh);
		}
	}

	// A set that does not fit a small atlas is lowered until it fits.
	{
		ShadowAtlasPlanner planner;
		planner.Reset(1024);
		std::vector<ShadowTileRequest> requests;
		for (std::uint64_t key = 1; key <= 4; ++key)
			requests.push_back(Request(key, ShadowTileKind::POINT, 0, 100.0f - static_cast<float>(key)));
		for (std::uint64_t key = 5; key <= 8; ++key)
			requests.push_back(Request(key, ShadowTileKind::SPOT, 0, 100.0f - static_cast<float>(key)));
		planner.Update(requests, 1, 8);
		CHECK(planner.GetTiles().size() == std::size_t(8));
		CHECK(planner.GetDropped().empty());
		CHECK(LayoutValid(planner));
		bool lowered = false;
		for (const ShadowTile &tile : planner.GetTiles())
			lowered = lowered || tile.tier > 0;
		CHECK(lowered);

		const std::vector<ShadowTile> first = planner.GetTiles();
		planner.Update(requests, 2, 8);
		CHECK(planner.GetRefreshedCount() == 0);
		for (std::size_t i = 0; i < first.size(); ++i)
			CHECK(SameRect(first[i], planner.GetTiles()[i]));
	}

	// A set that cannot fit even at the lowest tier drops the lowest-ranked lights.
	{
		ShadowAtlasPlanner planner;
		planner.Reset(1024);
		std::vector<ShadowTileRequest> requests;
		for (std::uint64_t key = 1; key <= 40; ++key)
			requests.push_back(Request(key, ShadowTileKind::POINT, 0, 1000.0f - static_cast<float>(key)));
		planner.Update(requests, 1, 8);
		CHECK(planner.GetTiles().size() + planner.GetDropped().size() == std::size_t(40));
		CHECK(!planner.GetTiles().empty());
		CHECK(LayoutValid(planner));
		// Keys are ranked by score, so the dropped lights are the tail.
		for (const ShadowTile &tile : planner.GetTiles())
			CHECK(!Contains(planner.GetDropped(), tile.key));
		const std::uint64_t kept = planner.GetTiles().size();
		CHECK(planner.GetDropped().size() == std::size_t(40) - kept);
		CHECK(Contains(planner.GetDropped(), 40));
		CHECK(!Contains(planner.GetDropped(), 1));
	}

	// A tier change re-renders the tile and leaves the others alone.
	{
		ShadowAtlasPlanner planner;
		std::vector<ShadowTileRequest> requests = Spots(4, 0);
		planner.Update(requests, 1, 64);
		const std::vector<ShadowTile> first = planner.GetTiles();
		requests[1].tier = 1;
		planner.Update(requests, 2, 64);
		CHECK(planner.GetRefreshedCount() == 1);
		CHECK(Refreshes(planner, 2));
		CHECK(LayoutValid(planner));
		const ShadowTile *changed = planner.Find(2);
		CHECK(changed != nullptr && changed->tier == 1 && changed->width == 516);
		for (std::size_t i = 0; i < first.size(); ++i)
		{
			if (first[i].key == 2)
				continue;
			CHECK(SameRect(first[i], *planner.Find(first[i].key)));
			CHECK(!Refreshes(planner, first[i].key));
		}
	}

	// Nine tier-0 spot tiles fill a 3084 atlas exactly. A tile that shrinks
	// and asks for tier 0 again keeps its smaller rect when the upgrade
	// does not fit.
	{
		ShadowAtlasPlanner planner;
		planner.Reset(3084);
		std::vector<ShadowTileRequest> requests = Spots(9, 0);
		planner.Update(requests, 1, 64);
		CHECK(planner.GetTiles().size() == std::size_t(9));
		CHECK(planner.GetDropped().empty());
		requests[8].tier = 1;
		planner.Update(requests, 2, 64);
		const ShadowTile shrunk = *planner.Find(9);
		CHECK(shrunk.tier == 1 && shrunk.refresh);
		requests[8].tier = 0;
		planner.Update(requests, 3, 64);
		CHECK(planner.GetTiles().size() == std::size_t(9));
		CHECK(SameRect(shrunk, *planner.Find(9)));
		CHECK(!Refreshes(planner, 9));
	}

	// A light that leaves the budget is not sampled, and its rect stays
	// reserved for the grace period before another light can take it.
	{
		ShadowAtlasPlanner planner;
		planner.Reset(3084);
		std::vector<ShadowTileRequest> requests = Spots(9, 0);
		planner.Update(requests, 1, 64);
		requests.pop_back();
		planner.Update(requests, 2, 64);
		CHECK(planner.GetTiles().size() == std::size_t(8));
		CHECK(planner.Find(9) == nullptr);

		requests.push_back(Request(10, ShadowTileKind::SPOT, 0, 0.0f));
		planner.Update(requests, 3, 64);
		CHECK(Contains(planner.GetDropped(), 10));
		planner.Update(requests, 5, 64);
		CHECK(Contains(planner.GetDropped(), 10));
		planner.Update(requests, 6, 64);
		CHECK(planner.GetDropped().empty());
		CHECK(planner.Find(10) != nullptr);
		CHECK(LayoutValid(planner));
	}

	// Refresh schedule: state and caster changes force a refresh, a skinned
	// caster refreshes every frame, interval refreshes are capped.
	{
		ShadowAtlasPlanner planner;
		std::vector<ShadowTileRequest> requests = Spots(8, 2);
		planner.Update(requests, 1, 64);
		CHECK(planner.GetRefreshedCount() == 8);
		planner.Update(requests, 2, 64);
		CHECK(planner.GetRefreshedCount() == 0);

		requests[0].stateHash = 7;
		planner.Update(requests, 3, 64);
		CHECK(planner.GetRefreshedCount() == 1 && Refreshes(planner, 1));
		planner.Update(requests, 4, 64);
		CHECK(planner.GetRefreshedCount() == 0);

		requests[1].casterHash = 9;
		planner.Update(requests, 5, 64);
		CHECK(planner.GetRefreshedCount() == 1 && Refreshes(planner, 2));
		planner.Update(requests, 6, 64);
		CHECK(planner.GetRefreshedCount() == 0);

		requests[2].skinnedCaster = true;
		planner.Update(requests, 7, 64);
		CHECK(planner.GetRefreshedCount() == 1 && Refreshes(planner, 3));
		planner.Update(requests, 8, 64);
		CHECK(planner.GetRefreshedCount() == 1 && Refreshes(planner, 3));

		requests[2].skinnedCaster = false;
		planner.Update(requests, 9, 0);
		CHECK(planner.GetRefreshedCount() == 8);
		planner.Update(requests, 10, 0);
		CHECK(planner.GetRefreshedCount() == 8);
	}

	// Interval 8 with 8 static tiles: one scheduled refresh per frame, and
	// every tile is refreshed once per 8 frames.
	{
		ShadowAtlasPlanner planner;
		const std::vector<ShadowTileRequest> requests = Spots(8, 2);
		planner.Update(requests, 1, 8);
		CHECK(planner.GetRefreshedCount() == 8);
		for (std::uint64_t frame = 2; frame <= 8; ++frame)
		{
			planner.Update(requests, frame, 8);
			CHECK(planner.GetRefreshedCount() == 0);
		}
		std::vector<int> refreshes(9, 0);
		for (std::uint64_t frame = 9; frame <= 16; ++frame)
		{
			planner.Update(requests, frame, 8);
			CHECK(planner.GetRefreshedCount() == 1);
			for (const ShadowTile &tile : planner.GetTiles())
				if (tile.refresh)
					++refreshes[tile.key];
		}
		for (std::uint64_t key = 1; key <= 8; ++key)
			CHECK(refreshes[key] == 1);
	}

	// A new atlas size invalidates every tile; the layout is deterministic.
	{
		ShadowAtlasPlanner planner;
		const std::vector<ShadowTileRequest> requests = Spots(6, 1);
		planner.Update(requests, 1, 64);
		const std::vector<ShadowTile> first = planner.GetTiles();
		planner.Reset(2048);
		planner.Update(requests, 2, 64);
		CHECK(planner.GetRefreshedCount() == 6);
		CHECK(LayoutValid(planner));
		bool moved = false;
		for (std::size_t i = 0; i < first.size(); ++i)
			moved = moved || !SameRect(first[i], planner.GetTiles()[i]);
		CHECK(moved);

		ShadowAtlasPlanner other;
		other.Update(requests, 1, 64);
		for (std::size_t i = 0; i < first.size(); ++i)
			CHECK(SameRect(first[i], other.GetTiles()[i]));
	}

	// Duplicate request keys keep the first tile and never leak a second rect.
	{
		ShadowAtlasPlanner planner;
		planner.Reset(1024);
		std::vector<ShadowTileRequest> requests;
		requests.push_back(Request(7, ShadowTileKind::SPOT, 1, 3.0f));
		requests.push_back(Request(7, ShadowTileKind::SPOT, 2, 2.0f));
		requests.push_back(Request(7, ShadowTileKind::SPOT, 1, 1.0f));
		planner.Update(requests, 1, 64);
		CHECK(planner.GetTiles().size() == std::size_t(1));
		CHECK(planner.GetDropped().empty());
		CHECK(planner.Find(7) != nullptr && planner.Find(7)->tier == 1);
		CHECK(LayoutValid(planner));
		planner.Update(requests, 2, 64);
		CHECK(planner.GetTiles().size() == std::size_t(1));
		CHECK(planner.GetRefreshedCount() == 0);
		CHECK(LayoutValid(planner));
	}

	if (failures != 0)
		return 1;
	std::cout << "Shadow atlas planner tests passed" << std::endl;
	return 0;
}
