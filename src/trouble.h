/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file trouble.h Finds out what is wrong with trains and stations. */

#ifndef TROUBLE_H
#define TROUBLE_H

#include "cargo_type.h"
#include "company_type.h"
#include "station_type.h"
#include "tile_type.h"
#include "vehicle_type.h"

/** What can be wrong. */
enum class TroubleKind : uint8_t {
	None, ///< Nothing.
	Waiting, ///< Nothing, it waits for a train that goes on by itself.
	Unclear, ///< It stands still, but the reason was not found.
	Stopped, ///< The player stopped it.
	InDepot, ///< It is stopped in a depot.
	Crashed, ///< It had an accident.
	BrokenDown, ///< It is being repaired.
	NoPower, ///< The engine gets no power on this track.
	FullLoad, ///< It waits for a full load.
	Circle, ///< Trains wait for each other.
	Platforms, ///< All platforms of the next stop are taken.
	FewOrders, ///< It has less than two stops.
	BadOrder, ///< It can't use one of its stops.
	Gap, ///< There is no track to the next stop.
	OneWay, ///< A one-way signal is in the way.
	WrongTrack, ///< It can't use the type of track.
	Lost, ///< It does not find the way, but the reason was not found.
	Unreliable, ///< It breaks down often.
	Old, ///< It is very old.
	LosesWaiting, ///< It loses money because it waits for free track.
	LosesEmpty, ///< It loses money because it is nearly empty.
	LosesShort, ///< It loses money because the way is short.
	LosesStanding, ///< It loses money because it stands in stations.
	Loses, ///< It loses money, but the reason was not found.
	Unserved, ///< Nobody comes to a station where cargo is waiting.
	End,
};

/** What is wrong with a train or a station. */
struct Trouble {
	TroubleKind kind = TroubleKind::None; ///< What is wrong.
	bool mark = false; ///< Whether it needs attention.
	VehicleID train = VehicleID::Invalid(); ///< The train this is about, if any.
	VehicleID cause = VehicleID::Invalid(); ///< The train that is the reason. It may be the same.
	VehicleID turn = VehicleID::Invalid(); ///< For #TroubleKind::Circle: a train that has a free way in the other direction, if any.
	StationID station = StationID::Invalid(); ///< The station this is about, or where the reason is.
	TileIndex place = INVALID_TILE; ///< Where the reason is.
	uint days = 0; ///< How long the train has been standing still; \c 0 when that is not known.
	CargoType cargo = INVALID_CARGO; ///< What is waited for, or what is waiting.
	uint amount = 0; ///< How much of it there is; for losses the percentage or the distance.
	uint capacity = 0; ///< How much of it there should be.
	std::vector<VehicleID> held_up{}; ///< All trains that wait because of this.
	std::vector<TileIndex> way{}; ///< The way from the train to the reason.

	bool IsLoss() const { return this->kind >= TroubleKind::LosesWaiting && this->kind <= TroubleKind::Loses; }
};

/** Something that may help. All of these are single commands that the player can give as well. */
enum class TroubleRemedy : uint8_t {
	Start, ///< Start the train that is the reason.
	Leave, ///< Let the train that is the reason leave without a full load.
	Turn, ///< Let #Trouble::turn drive in the other direction.
	Service, ///< Send the train for service.
	Depot, ///< Send the train to a depot, and stop it there.
};

Trouble FindTrouble(VehicleID train);
Trouble FindTrouble(StationID station);
std::optional<TroubleRemedy> GetRemedy(const Trouble &trouble);
bool ApplyRemedy(const Trouble &trouble, TroubleRemedy remedy);

std::span<const Trouble> GetTroubles();
bool UpdateTroubles(CompanyID company, bool at_once);
void ResetTroubles();
void ConsoleWhatIsWrong(CompanyID company, bool help);

#endif /* TROUBLE_H */
