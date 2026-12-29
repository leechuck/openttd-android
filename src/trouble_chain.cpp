/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file trouble_chain.cpp Finds out who is to blame when trains wait for each other. */

#include "stdafx.h"

#include "trouble_chain.h"

#include "safeguards.h"

/** Follows chains of waiting trains. */
struct ChainFollower {
	const std::function<const ChainLink &(uint32_t)> &get; ///< Tells about a train.
	std::vector<uint32_t> path; ///< The trains between the first one and the current one.
	std::map<uint32_t, ChainRoot> done; ///< What was found for others.

	ChainRoot Follow(uint32_t train)
	{
		if (auto it = this->done.find(train); it != this->done.end()) return it->second;
		if (auto it = std::ranges::find(this->path, train); it != this->path.end()) {
			std::vector<uint32_t> circle(it, this->path.end());
			std::ranges::sort(circle);
			return {ChainRoot::Kind::Circle, circle.front(), std::move(circle)};
		}

		const ChainLink &link = this->get(train);
		if (link.state == ChainLink::State::Fine) return {ChainRoot::Kind::Fine, train, {}};
		if (link.state == ChainLink::State::Cause) return {ChainRoot::Kind::Cause, train, {}};

		ChainRoot best{ChainRoot::Kind::Unclear, train, {}};
		bool first = true;
		this->path.push_back(train);
		for (uint32_t blocker : link.blockers) {
			ChainRoot root = this->Follow(blocker);
			/* One that goes on is enough. Else a clear reason is better than a circle, as solving it may open the circle. */
			if (first || Rank(root.kind) > Rank(best.kind)) best = std::move(root);
			first = false;
			if (best.kind == ChainRoot::Kind::Fine) break;
		}
		this->path.pop_back();
		/* Within a circle the result depends on where it began. */
		if (best.kind != ChainRoot::Kind::Circle) this->done.emplace(train, best);
		return best;
	}

	static int Rank(ChainRoot::Kind kind)
	{
		switch (kind) {
			case ChainRoot::Kind::Fine: return 3;
			case ChainRoot::Kind::Cause: return 2;
			case ChainRoot::Kind::Circle: return 1;
			default: return 0;
		}
	}
};

/**
 * Find out who is to blame for a train that waits.
 * @param train The train.
 * @param get Tells about a train; the result has to stay valid.
 * @return The end of the chain.
 */
ChainRoot FindChainRoot(uint32_t train, const std::function<const ChainLink &(uint32_t)> &get)
{
	ChainFollower follower{get, {}, {}};
	return follower.Follow(train);
}
