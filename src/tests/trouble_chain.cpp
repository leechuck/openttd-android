/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file trouble_chain.cpp Test functionality from trouble_chain.cpp. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../trouble_chain.h"

#include "../safeguards.h"

using State = ChainLink::State;
using Kind = ChainRoot::Kind;

static ChainRoot Find(uint32_t train, const std::map<uint32_t, ChainLink> &links)
{
	return FindChainRoot(train, [&links](uint32_t id) -> const ChainLink & { return links.at(id); });
}

TEST_CASE("TroubleChain - One after the other")
{
	std::map<uint32_t, ChainLink> links{{12, {State::Waits, {9}}}, {9, {State::Waits, {7}}}, {7, {State::Cause, {}}}};
	CHECK(Find(12, links) == ChainRoot{Kind::Cause, 7, {}});
	CHECK(Find(7, links) == ChainRoot{Kind::Cause, 7, {}});

	links[7].state = State::Fine;
	CHECK(Find(12, links) == ChainRoot{Kind::Fine, 7, {}});

	links[7] = {State::Waits, {}};
	CHECK(Find(12, links) == ChainRoot{Kind::Unclear, 7, {}});
}

TEST_CASE("TroubleChain - Circle")
{
	std::map<uint32_t, ChainLink> links{{1, {State::Waits, {5}}}, {5, {State::Waits, {3}}}, {3, {State::Waits, {5}}}};
	CHECK(Find(1, links) == ChainRoot{Kind::Circle, 3, {3, 5}});
	CHECK(Find(3, links) == ChainRoot{Kind::Circle, 3, {3, 5}});
	CHECK(Find(5, links) == ChainRoot{Kind::Circle, 3, {3, 5}});

	/* A train that waits for itself is no reason to go on forever either. */
	CHECK(Find(4, {{4, {State::Waits, {4}}}}) == ChainRoot{Kind::Circle, 4, {4}});
}

TEST_CASE("TroubleChain - Several in the way")
{
	/* Two platforms: one train is stuck, the other one leaves soon. */
	std::map<uint32_t, ChainLink> links{{1, {State::Waits, {2, 3}}}, {2, {State::Cause, {}}}, {3, {State::Fine, {}}}};
	CHECK(Find(1, links) == ChainRoot{Kind::Fine, 3, {}});

	links[3] = {State::Waits, {1}};
	CHECK(Find(1, links) == ChainRoot{Kind::Cause, 2, {}});
	/* Found through a train that is part of a circle as well. */
	CHECK(Find(3, links) == ChainRoot{Kind::Cause, 2, {}});
}
