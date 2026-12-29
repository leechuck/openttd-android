/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file trouble_chain.h Finds out who is to blame when trains wait for each other. */

#ifndef TROUBLE_CHAIN_H
#define TROUBLE_CHAIN_H

#include <functional>

/** What is known about a train on its own. */
struct ChainLink {
	/** What a train is doing. */
	enum class State : uint8_t {
		Fine, ///< It will go on by itself.
		Cause, ///< It will not go on, and the reason is this train.
		Waits, ///< It waits for others.
	};

	State state = State::Fine; ///< What it is doing.
	std::vector<uint32_t> blockers; ///< For #State::Waits: the trains in the way. It can go on when any of them goes away.
};

/** Why a train waits. */
struct ChainRoot {
	/** The kind of reason. */
	enum class Kind : uint8_t {
		Fine, ///< The train at the end of the chain will go on by itself.
		Cause, ///< The train at the end of the chain is the reason.
		Circle, ///< Trains wait for each other.
		Unclear, ///< A train waits, but not for another train.
	};

	Kind kind = Kind::Unclear; ///< The kind of reason.
	uint32_t train = 0; ///< The train at the end of the chain; for a circle, the lowest number.
	std::vector<uint32_t> circle; ///< The trains that wait for each other.

	bool operator==(const ChainRoot &) const = default;
};

ChainRoot FindChainRoot(uint32_t train, const std::function<const ChainLink &(uint32_t)> &get);

#endif /* TROUBLE_CHAIN_H */
