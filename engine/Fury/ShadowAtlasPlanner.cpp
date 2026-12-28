#include "Fury/ShadowAtlasPlanner.h"

#include <algorithm>
#include <unordered_set>

namespace fury
{
	namespace
	{
		int ClampTier(int tier)
		{
			return tier < 0 ? 0 : (tier > ShadowTile::kMaxTier ? ShadowTile::kMaxTier : tier);
		}
	}

	ShadowAtlasPlanner::ShadowAtlasPlanner()
	{
		Reset(4096);
	}

	int ShadowAtlasPlanner::TierForPixelRadius(float pixels, float viewportHeight)
	{
		if (pixels >= 0.35f * viewportHeight)
			return 0;
		if (pixels >= 0.10f * viewportHeight)
			return 1;
		return 2;
	}

	int ShadowAtlasPlanner::ExpandedWidth(ShadowTileKind kind, int tier)
	{
		const int face = ShadowTile::FaceSize(kind, tier) + 2 * ShadowTile::kGutter;
		return kind == ShadowTileKind::POINT ? 3 * face : face;
	}

	int ShadowAtlasPlanner::ExpandedHeight(ShadowTileKind kind, int tier)
	{
		const int face = ShadowTile::FaceSize(kind, tier) + 2 * ShadowTile::kGutter;
		return kind == ShadowTileKind::POINT ? 2 * face : face;
	}

	void ShadowAtlasPlanner::Reset(int atlasSize)
	{
		m_AtlasSize = atlasSize > 0 ? atlasSize : 0;
		m_Free.clear();
		if (m_AtlasSize > 0)
			m_Free.push_back({ 0, 0, m_AtlasSize, m_AtlasSize });
		m_Active.clear();
		m_Released.clear();
		m_Tiles.clear();
		m_Dropped.clear();
		m_RefreshedCount = 0;
	}

	void ShadowAtlasPlanner::Subtract(std::vector<Rect> &freeList, const Rect &obstacle)
	{
		std::vector<Rect> next;
		for (const Rect &rect : freeList)
		{
			const int x0 = std::max(rect.x, obstacle.x);
			const int y0 = std::max(rect.y, obstacle.y);
			const int x1 = std::min(rect.x + rect.width, obstacle.x + obstacle.width);
			const int y1 = std::min(rect.y + rect.height, obstacle.y + obstacle.height);
			if (x0 >= x1 || y0 >= y1)
			{
				next.push_back(rect);
				continue;
			}
			if (rect.x < x0)
				next.push_back({ rect.x, rect.y, x0 - rect.x, rect.height });
			if (x1 < rect.x + rect.width)
				next.push_back({ x1, rect.y, rect.x + rect.width - x1, rect.height });
			if (rect.y < y0)
				next.push_back({ x0, rect.y, x1 - x0, y0 - rect.y });
			if (y1 < rect.y + rect.height)
				next.push_back({ x0, y1, x1 - x0, rect.y + rect.height - y1 });
		}
		freeList.swap(next);
	}

	bool ShadowAtlasPlanner::Fits(const std::vector<Rect> &freeList, ShadowTileKind kind, int tier)
	{
		const int width = ExpandedWidth(kind, tier);
		const int height = ExpandedHeight(kind, tier);
		for (const Rect &rect : freeList)
		{
			if (rect.width >= width && rect.height >= height)
				return true;
		}
		return false;
	}

	std::vector<std::size_t> ShadowAtlasPlanner::ChooseShelf(const std::vector<Item> &items, const std::vector<bool> &available,
		int width, int height)
	{
		std::vector<std::size_t> candidates;
		for (std::size_t i = 0; i < items.size(); ++i)
		{
			if (!available[i])
				continue;
			if (ExpandedWidth(items[i].request->kind, items[i].tier) > width
				|| ExpandedHeight(items[i].request->kind, items[i].tier) > height)
				continue;
			candidates.push_back(i);
		}
		if (candidates.empty())
			return candidates;

		// Every expanded width is a multiple of four, so the knapsack runs
		// on quarter-texel units.
		const int capacity = width / 4;
		const std::size_t count = candidates.size();
		std::vector<std::vector<int>> used(count + 1, std::vector<int>(capacity + 1, 0));
		for (std::size_t i = 1; i <= count; ++i)
		{
			const int w = ExpandedWidth(items[candidates[i - 1]].request->kind, items[candidates[i - 1]].tier) / 4;
			for (int c = 0; c <= capacity; ++c)
			{
				used[i][c] = used[i - 1][c];
				if (c >= w && used[i - 1][c - w] + w > used[i][c])
					used[i][c] = used[i - 1][c - w] + w;
			}
		}
		std::vector<std::size_t> chosen;
		int c = capacity;
		for (std::size_t i = count; i >= 1; --i)
		{
			if (used[i][c] == used[i - 1][c])
				continue;
			const int w = ExpandedWidth(items[candidates[i - 1]].request->kind, items[candidates[i - 1]].tier) / 4;
			chosen.push_back(candidates[i - 1]);
			c -= w;
		}
		std::sort(chosen.begin(), chosen.end());
		return chosen;
	}

	bool ShadowAtlasPlanner::ShelfPack(std::vector<Rect> &freeList, const std::vector<Item> &items, std::vector<ShadowTile> &out)
	{
		out.clear();
		std::vector<Rect> holes = freeList;
		std::sort(holes.begin(), holes.end(), [](const Rect &a, const Rect &b) {
			return a.y != b.y ? a.y < b.y : a.x < b.x;
		});
		std::vector<bool> available(items.size(), true);
		std::size_t remaining = items.size();
		std::vector<Rect> nextFree;
		for (const Rect &hole : holes)
		{
			const int bottom = hole.y + hole.height;
			int y = hole.y;
			while (remaining > 0 && y < bottom)
			{
				const std::vector<std::size_t> chosen = ChooseShelf(items, available, hole.width, bottom - y);
				if (chosen.empty())
					break;
				int x = hole.x;
				int shelfHeight = 0;
				for (std::size_t index : chosen)
				{
					ShadowTile tile;
					tile.key = items[index].request->key;
					tile.kind = items[index].request->kind;
					tile.tier = items[index].tier;
					tile.width = ExpandedWidth(tile.kind, tile.tier);
					tile.height = ExpandedHeight(tile.kind, tile.tier);
					tile.x = x;
					tile.y = y;
					x += tile.width;
					shelfHeight = std::max(shelfHeight, tile.height);
					out.push_back(tile);
					available[index] = false;
					--remaining;
				}
				if (x < hole.x + hole.width)
					nextFree.push_back({ x, y, hole.x + hole.width - x, shelfHeight });
				y += shelfHeight;
			}
			if (y < bottom)
				nextFree.push_back({ hole.x, y, hole.width, bottom - y });
		}
		if (remaining != 0)
			return false;
		freeList.swap(nextFree);
		return true;
	}

	bool ShadowAtlasPlanner::TryPlace(std::vector<Rect> &freeList, std::vector<Item> items, std::vector<ShadowTile> &out)
	{
		const std::vector<Rect> initial = freeList;
		auto tallestFirst = [](const Item &a, const Item &b) {
			const int heightA = ExpandedHeight(a.request->kind, a.tier);
			const int heightB = ExpandedHeight(b.request->kind, b.tier);
			if (heightA != heightB)
				return heightA > heightB;
			const int widthA = ExpandedWidth(a.request->kind, a.tier);
			const int widthB = ExpandedWidth(b.request->kind, b.tier);
			if (widthA != widthB)
				return widthA > widthB;
			return a.request->key < b.request->key;
		};
		std::sort(items.begin(), items.end(), tallestFirst);

		for (;;)
		{
			freeList = initial;
			if (ShelfPack(freeList, items, out))
				return true;

			std::vector<bool> placed(items.size(), false);
			for (const ShadowTile &tile : out)
			{
				for (std::size_t i = 0; i < items.size(); ++i)
					if (items[i].request->key == tile.key)
						placed[i] = true;
			}
			bool degraded = false;
			for (std::size_t i = 0; i < items.size(); ++i)
			{
				if (placed[i])
					continue;
				if (items[i].tier >= ShadowTile::kMaxTier)
				{
					out.clear();
					return false;
				}
				++items[i].tier;
				degraded = true;
			}
			if (!degraded)
			{
				out.clear();
				return false;
			}
			std::sort(items.begin(), items.end(), tallestFirst);
		}
	}

	std::vector<ShadowAtlasPlanner::Rect> ShadowAtlasPlanner::FullFreeList() const
	{
		std::vector<Rect> freeList;
		if (m_AtlasSize > 0)
			freeList.push_back({ 0, 0, m_AtlasSize, m_AtlasSize });
		for (const Released &released : m_Released)
			Subtract(freeList, released.rect);
		return freeList;
	}

	const ShadowTile *ShadowAtlasPlanner::Find(std::uint64_t key) const
	{
		for (const ShadowTile &tile : m_Tiles)
			if (tile.key == key)
				return &tile;
		return nullptr;
	}

	void ShadowAtlasPlanner::Update(const std::vector<ShadowTileRequest> &requests, std::uint64_t frameIndex, int updateInterval)
	{
		m_Tiles.clear();
		m_Dropped.clear();
		m_RefreshedCount = 0;

		for (auto it = m_Released.begin(); it != m_Released.end();)
		{
			if (frameIndex - it->frame > kReleaseGraceFrames)
			{
				m_Free.push_back(it->rect);
				it = m_Released.erase(it);
			}
			else
				++it;
		}

		std::unordered_map<std::uint64_t, const ShadowTileRequest *> byKey;
		std::vector<const ShadowTileRequest *> uniqueRequests;
		std::unordered_set<std::uint64_t> seen;
		for (const ShadowTileRequest &request : requests)
		{
			if (seen.insert(request.key).second)
			{
				byKey[request.key] = &request;
				uniqueRequests.push_back(&request);
			}
		}

		// New or re-tiered lights are placed around the tiles that stay.
		// A re-tiered light's old rect is still reserved during the attempt.
		std::vector<Item> pending;
		std::unordered_map<std::uint64_t, Entry> reTiered;
		for (const ShadowTileRequest *ptr : uniqueRequests)
		{
			const ShadowTileRequest &request = *ptr;
			const int tier = ClampTier(request.tier);
			auto it = m_Active.find(request.key);
			if (it == m_Active.end())
			{
				pending.push_back({ &request, tier });
				continue;
			}
			if (it->second.tile.kind == request.kind && it->second.tile.tier == tier)
				continue;
			// An upgrade is attempted only when the larger rect fits the free space.
			if (it->second.tile.kind == request.kind && tier < it->second.tile.tier
				&& !Fits(m_Free, request.kind, tier))
				continue;
			reTiered[request.key] = it->second;
			m_Active.erase(it);
			pending.push_back({ &request, tier });
		}

		// Lights that left the budget keep their rect for the grace period
		// and are never sampled.
		for (auto it = m_Active.begin(); it != m_Active.end();)
		{
			if (byKey.find(it->first) != byKey.end())
			{
				++it;
				continue;
			}
			const ShadowTile &tile = it->second.tile;
			m_Released.push_back({ { tile.x, tile.y, tile.width, tile.height }, frameIndex });
			it = m_Active.erase(it);
		}

		if (!pending.empty())
		{
			std::vector<ShadowTile> placed;
			std::vector<Rect> freeList = m_Free;
			if (TryPlace(freeList, pending, placed))
			{
				m_Free = std::move(freeList);
				for (const ShadowTile &tile : placed)
				{
					auto old = reTiered.find(tile.key);
					const int requestedTier = ClampTier(byKey[tile.key]->tier);
					if (old != reTiered.end() && (tile.tier == old->second.tile.tier
						|| (requestedTier < old->second.tile.tier && tile.tier > old->second.tile.tier)))
					{
						// The attempt landed on no better tier than the light already holds.
						m_Free.push_back({ tile.x, tile.y, tile.width, tile.height });
						old->second.fresh = false;
						m_Active[tile.key] = old->second;
						continue;
					}
					if (old != reTiered.end())
					{
						const ShadowTile &previous = old->second.tile;
						m_Released.push_back({ { previous.x, previous.y, previous.width, previous.height }, frameIndex });
					}
					Entry entry;
					entry.tile = tile;
					m_Active[tile.key] = entry;
				}
			}
			else
			{
				// Repack every request from scratch around the grace rects,
				// then drop the lowest-ranked lights until the set fits.
				std::vector<Item> all;
				for (const ShadowTileRequest *ptr : uniqueRequests)
					all.push_back({ ptr, ClampTier(ptr->tier) });
				std::vector<Rect> full = FullFreeList();
				std::vector<ShadowTile> repacked;
				bool fits = TryPlace(full, all, repacked);
				while (!fits && !all.empty())
				{
					auto lowest = std::min_element(all.begin(), all.end(), [](const Item &a, const Item &b) {
						if (a.request->score != b.request->score)
							return a.request->score < b.request->score;
						return a.request->key > b.request->key;
					});
					m_Dropped.push_back(lowest->request->key);
					all.erase(lowest);
					full = FullFreeList();
					repacked.clear();
					fits = all.empty() || TryPlace(full, all, repacked);
				}
				m_Free = std::move(full);
				m_Active.clear();
				for (const ShadowTile &tile : repacked)
				{
					Entry entry;
					entry.tile = tile;
					m_Active[tile.key] = entry;
				}
			}
		}

		std::vector<const ShadowTileRequest *> tileRequests;
		for (const ShadowTileRequest *ptr : uniqueRequests)
		{
			const ShadowTileRequest &request = *ptr;
			auto it = m_Active.find(request.key);
			if (it == m_Active.end())
				continue;
			Entry &entry = it->second;
			ShadowTile tile = entry.tile;
			tile.refresh = entry.fresh || entry.stateHash != request.stateHash
				|| entry.casterHash != request.casterHash || request.skinnedCaster;
			entry.fresh = false;
			entry.stateHash = request.stateHash;
			entry.casterHash = request.casterHash;
			m_Tiles.push_back(tile);
			tileRequests.push_back(&request);
		}

		if (updateInterval <= 0)
		{
			for (ShadowTile &tile : m_Tiles)
				tile.refresh = true;
		}
		else
		{
			std::vector<std::size_t> due;
			for (std::size_t i = 0; i < m_Tiles.size(); ++i)
			{
				if (m_Tiles[i].refresh)
					continue;
				if (frameIndex - m_Tiles[i].lastRenderedFrame >= static_cast<std::uint64_t>(updateInterval))
					due.push_back(i);
			}
			std::sort(due.begin(), due.end(), [&](std::size_t a, std::size_t b) {
				if (tileRequests[a]->score != tileRequests[b]->score)
					return tileRequests[a]->score > tileRequests[b]->score;
				return tileRequests[a]->key < tileRequests[b]->key;
			});
			const std::size_t interval = static_cast<std::size_t>(updateInterval);
			const std::size_t cap = (m_Tiles.size() + interval - 1) / interval;
			for (std::size_t i = 0; i < due.size() && i < cap; ++i)
				m_Tiles[due[i]].refresh = true;
		}

		for (ShadowTile &tile : m_Tiles)
		{
			if (tile.refresh)
			{
				tile.lastRenderedFrame = frameIndex;
				++m_RefreshedCount;
			}
			m_Active[tile.key].tile = tile;
		}
	}
}
