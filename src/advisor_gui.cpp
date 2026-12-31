/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file advisor_gui.cpp Reports about stations, and suggestions what to improve. */

#include "stdafx.h"
#include "advisor_gui.h"
#include "cargotype.h"
#include "company_base.h"
#include "company_func.h"
#include "core/backup_type.hpp"
#include "gfx_func.h"
#include "industry.h"
#include "linkgraph/linkgraph.h"
#include "map_func.h"
#include "misc/history_type.hpp"
#include "openttd.h"
#include "order_base.h"
#include "overtaking.h"
#include "palette_func.h"
#include "rail_map.h"
#include "settings_type.h"
#include "station_base.h"
#include "station_map.h"
#include "station_rating.h"
#include "strings_func.h"
#include "touch_func.h"
#include "timer/timer.h"
#include "timer/timer_game_economy.h"
#include "timer/timer_game_tick.h"
#include "timer/timer_window.h"
#include "town.h"
#include "train.h"
#include "train_planner_gui.h"
#include "train_route.h"
#include "train_route_gui.h"
#include "trouble.h"
#include "trouble_gui.h"
#include "vehicle_gui.h"
#include "viewport_func.h"
#include "window_func.h"
#include "window_gui.h"
#include "zoom_func.h"

#include "widgets/advisor_widget.h"

#include "table/strings.h"

#include "safeguards.h"

static constexpr int WAITING_TICKS = 3 * Ticks::DAY_TICKS; ///< After this time at a signal a train counts as waiting.
static constexpr size_t MAX_SAME_ADVICE = 4; ///< Never show more suggestions of the same kind.

/** Part of a report. */
struct ReportLine {
	std::string text; ///< The text to show.
	std::optional<int> bar = std::nullopt; ///< Percentage to show as a bar.
	std::variant<std::monostate, StationID, VehicleID, IndustryID, TileIndex, Trouble, TrainRoute, OvertakingPlan> target{}; ///< What to show when clicking the line.
	bool heading = false; ///< Whether something new starts here.

	int top = 0; ///< Position within the report.
	int height = 0; ///< Height within the report.
};

using Report = std::vector<ReportLine>; ///< A complete report.

/** Convert a rating to a percentage. */
static int ToPercentage(int rating)
{
	return rating * 100 / MAX_STATION_RATING;
}

/** Give a mark for a percentage, like at school. */
static std::string_view GetMark(int percentage)
{
	if (percentage >= 75) return "A";
	if (percentage >= 60) return "B";
	if (percentage >= 45) return "C";
	if (percentage >= 30) return "D";
	return "E";
}

/** Number of platforms of a station. */
struct PlatformCount {
	uint total = 0; ///< All platforms.
	uint used = 0; ///< Those with a train, or reserved for one.
};

/** Count the platforms of a train station. */
static PlatformCount CountPlatforms(const Station *st)
{
	PlatformCount count;
	for (TileIndex tile : st->train_station) {
		if (!st->TileBelongsToRailStation(tile)) continue;
		TileIndexDiff delta = TileOffsByAxis(GetRailStationAxis(tile));
		TileIndex previous = tile - delta;
		if (IsValidTile(previous) && IsCompatibleTrainStationTile(previous, tile) && GetStationIndex(previous) == st->index) continue;

		count.total++;
		for (TileIndex t = tile; IsValidTile(t) && IsCompatibleTrainStationTile(t, tile) && GetStationIndex(t) == st->index; t += delta) {
			if (!HasStationReservation(t)) continue;
			count.used++;
			break;
		}
	}
	return count;
}

/** Whether the train is standing still in front of a signal for some time. */
static bool IsWaitingForPlatform(const Vehicle *v, StationID station)
{
	return v->type == VehicleType::Train && v->cur_speed == 0 && !v->vehstatus.Test(VehState::Stopped) && !v->IsInDepot() &&
		v->current_order.IsType(OT_GOTO_STATION) && v->current_order.GetDestination() == station &&
		Train::From(v)->wait_counter > WAITING_TICKS;
}

/** Monthly amounts of cargo at a station. */
struct Throughput {
	uint arriving = 0; ///< In the vehicles that arrive.
	uint leaving = 0; ///< In the vehicles that leave.
	uint capacity = 0; ///< Room in the vehicles that leave.
};

/** Get the amounts of cargo moved from and to a station. */
static Throughput GetThroughput(const GoodsEntry &ge)
{
	Throughput result;
	if (!LinkGraph::IsValidID(ge.link_graph)) return result;
	const LinkGraph &lg = *LinkGraph::Get(ge.link_graph);
	if (ge.node >= lg.Size()) return result;

	for (const auto &edge : lg[ge.node].edges) {
		result.leaving += lg.Monthly(edge.usage);
		result.capacity += lg.Monthly(edge.capacity);
	}
	for (NodeID node = 0; node < lg.Size(); node++) {
		if (node == ge.node || !lg[node].HasEdgeTo(ge.node)) continue;
		result.arriving += lg.Monthly(lg[node][ge.node].usage);
	}
	return result;
}

/**
 * Get the thing that would improve the rating most.
 * @param rating The parts of the rating.
 * @param st The station.
 * @param cargo The cargo.
 * @return A suggestion, or an empty string when it is fine as it is.
 */
static std::string GetRatingAdvice(const StationRating &rating, const Station *st, CargoType cargo)
{
	const GoodsEntry &ge = st->goods[cargo];
	if (!ge.HasVehicleEverTriedLoading()) return GetString(STR_ADVISOR_CARGO_NEVER);
	if (rating.custom.has_value()) return {};

	int pickup = StationRating::MAX_PICKUP - rating.pickup;
	int waiting = StationRating::MAX_WAITING - rating.waiting;
	int speed = StationRating::MAX_SPEED - rating.speed;
	int age = StationRating::MAX_AGE - rating.age;
	int most = std::max({pickup, waiting, speed, age});
	if (most < 20) return {};

	if (most == pickup) return GetString(STR_ADVISOR_CARGO_PICKUP);
	if (most == waiting) return GetString(STR_ADVISOR_CARGO_WAITING);
	if (most == speed) return GetString(STR_ADVISOR_CARGO_SPEED);
	return GetString(STR_ADVISOR_CARGO_AGE);
}

/** Get the days since a vehicle last tried to load. */
static int GetDaysSincePickup(const GoodsEntry &ge)
{
	return ge.time_since_pickup * Ticks::STATION_RATING_TICKS / Ticks::DAY_TICKS;
}

static constexpr int GOOD_ENOUGH_RATING = 90; ///< Percentage from which on a cargo does not need any advice.

/** Collect all there is to know about a station. */
static Report GetStationReport(const Station *st)
{
	Report report;

	uint cargoes = 0;
	int sum = 0;
	for (const CargoSpec *cs : CargoSpec::Iterate()) {
		const GoodsEntry &ge = st->goods[cs->Index()];
		if (!ge.HasRating()) continue;
		cargoes++;
		sum += ToPercentage(ge.rating);
	}
	if (Trouble trouble = FindTrouble(st->index); trouble.kind != TroubleKind::None) report.push_back({.text = GetTroubleText(trouble), .target = trouble, .heading = true});
	if (cargoes > 0) {
		int percentage = sum / cargoes;
		report.push_back({.text = GetString(STR_STATION_REPORT_OVERALL, GetMark(percentage), percentage), .bar = percentage, .heading = true});
	} else {
		report.push_back({.text = GetString(STR_STATION_REPORT_NO_CARGO), .heading = true});
	}

	uint vehicles = 0;
	uint waiting_trains = 0;
	for (const Vehicle *v : Vehicle::Iterate()) {
		if (!v->IsPrimaryVehicle() || v->orders == nullptr) continue;
		if (std::ranges::any_of(v->Orders(), [st](const Order &o) { return o.IsType(OT_GOTO_STATION) && o.GetDestination() == st->index; })) vehicles++;
		if (IsWaitingForPlatform(v, st->index)) waiting_trains++;
	}
	report.push_back({.text = GetString(STR_STATION_REPORT_VEHICLES, vehicles)});

	if (st->facilities.Test(StationFacility::Train)) {
		PlatformCount platforms = CountPlatforms(st);
		report.push_back({.text = GetString(STR_STATION_REPORT_PLATFORMS, platforms.total, platforms.used, waiting_trains)});
		if (waiting_trains > 0) report.push_back({.text = GetString(STR_STATION_REPORT_MORE_PLATFORMS)});
	}

	for (const CargoSpec *cs : CargoSpec::Iterate()) {
		CargoType cargo = cs->Index();
		const GoodsEntry &ge = st->goods[cargo];
		Throughput throughput = GetThroughput(ge);
		if (!ge.HasRating() && throughput.arriving == 0) continue;

		if (ge.HasRating()) {
			int percentage = ToPercentage(ge.rating);
			report.push_back({.text = GetString(STR_STATION_REPORT_CARGO, cs->name, GetMark(percentage), percentage), .bar = percentage, .heading = true});

			StationRating rating = GetStationRating(st, cs, &ge);
			if (rating.custom.has_value()) {
				report.push_back({.text = GetString(STR_STATION_REPORT_CUSTOM, ToPercentage(*rating.custom))});
			} else {
				report.push_back({.text = GetString(STR_STATION_REPORT_PICKUP, ToPercentage(rating.pickup), ToPercentage(StationRating::MAX_PICKUP), GetDaysSincePickup(ge))});
				report.push_back({.text = GetString(STR_STATION_REPORT_WAITING, ToPercentage(rating.waiting), ToPercentage(StationRating::MAX_WAITING), ge.AvailableCount())});
				report.push_back({.text = GetString(STR_STATION_REPORT_SPEED, ToPercentage(rating.speed), ToPercentage(StationRating::MAX_SPEED))});
			}
			report.push_back({.text = GetString(STR_STATION_REPORT_AGE, ToPercentage(rating.age), ToPercentage(StationRating::MAX_AGE))});
			report.push_back({.text = GetString(STR_STATION_REPORT_STATUE, ToPercentage(rating.statue), ToPercentage(StationRating::MAX_STATUE))});

			std::string advice = GetRatingAdvice(rating, st, cargo);
			if (percentage < GOOD_ENOUGH_RATING && !advice.empty()) report.push_back({.text = std::move(advice)});
		} else {
			report.push_back({.text = GetString(STR_STATION_REPORT_CARGO_DELIVERED, cs->name), .heading = true});
		}

		if (throughput.arriving > 0) report.push_back({.text = GetString(STR_STATION_REPORT_ARRIVING, cargo, throughput.arriving)});
		if (throughput.capacity > 0) {
			int full = static_cast<int>(static_cast<uint64_t>(throughput.leaving) * 100 / throughput.capacity);
			report.push_back({.text = GetString(STR_STATION_REPORT_LEAVING, cargo, throughput.leaving, full), .bar = full});
		}
	}
	return report;
}

/** Find track of the player that passes close enough to an industry for a station. */
static TileIndex FindTrackNear(const Industry *industry)
{
	TileArea area = industry->location;
	area.Expand(CA_TRAIN);
	for (TileIndex tile : area) {
		if (IsPlainRailTile(tile) && IsTileOwner(tile, _local_company)) return tile;
	}
	return INVALID_TILE;
}

/** Look for industries whose cargo is worth transporting. */
static void AddIndustryAdvice(Report &report)
{
	struct Chance {
		uint value; ///< To compare it with others.
		const Industry *from; ///< Where the cargo is produced.
		const Industry *to; ///< Where it is wanted.
		CargoType cargo; ///< The cargo.
		uint amount; ///< Production of the last month.
		uint distance; ///< Distance in tiles.
	};
	std::vector<Chance> chances;

	for (const Industry *from : Industry::Iterate()) {
		if (std::ranges::any_of(from->stations_near, [](const Station *st) { return st->owner == _local_company; })) continue;
		std::optional<Chance> best;
		for (const Industry::ProducedCargo &p : from->produced) {
			if (!IsValidCargoType(p.cargo)) continue;
			const auto &month = p.history[LAST_MONTH];
			if (month.production == 0 || month.transported > 0) continue;

			for (const Industry *to : Industry::Iterate()) {
				if (to == from || !to->IsCargoAccepted(p.cargo)) continue;
				uint distance = DistanceManhattan(from->location.tile, to->location.tile);
				/* Short trips pay little, and long lines are expensive to start with. */
				if (!IsInsideMM(distance, 20, 150)) continue;
				uint value = month.production * std::min(distance, 80U);
				if (!best.has_value() || value > best->value) best = {value, from, to, p.cargo, month.production, distance};
			}
		}
		if (best.has_value()) chances.push_back(*best);
	}

	std::ranges::sort(chances, std::greater{}, &Chance::value);
	if (chances.size() > MAX_SAME_ADVICE) chances.resize(MAX_SAME_ADVICE);
	for (const Chance &c : chances) {
		if (TileIndex track = FindTrackNear(c.from); track != INVALID_TILE) {
			report.push_back({.text = GetString(STR_ADVISOR_INDUSTRY_TRACK, c.from->index, c.cargo, c.amount), .target = track, .heading = true});
			continue;
		}
		report.push_back({.text = GetString(STR_ADVISOR_INDUSTRY, c.from->index, c.cargo, c.amount, c.to->index, c.distance), .target = c.from->index, .heading = true});
	}
}

/** Tell what is wrong with trains and stations. */
static void AddTroubleAdvice(Report &report)
{
	/* The player asks for it now, and wants to know everything. */
	UpdateTroubles(_local_company, true);
	std::map<TroubleKind, size_t> count;
	for (const Trouble &t : GetTroubles()) {
		if (count[t.kind]++ >= MAX_SAME_ADVICE) continue;
		report.push_back({.text = GetTroubleText(t), .target = t, .heading = true});
	}
}

/** Look for vehicles with problems. Trains are examined more closely, see #AddTroubleAdvice. */
static void AddVehicleAdvice(Report &report)
{
	size_t lost = 0, no_orders = 0, old = 0, losing = 0, unreliable = 0;
	auto add = [&report](size_t &count, StringID str, const Vehicle *v, auto... args) {
		if (count++ >= MAX_SAME_ADVICE) return;
		report.push_back({.text = GetString(str, v->index, args...), .target = v->index, .heading = true});
	};

	for (const Vehicle *v : Vehicle::Iterate()) {
		if (v->owner != _local_company || !v->IsPrimaryVehicle() || v->type == VehicleType::Train) continue;

		if (v->vehicle_flags.Test(VehicleFlag::PathfinderLost)) {
			add(lost, STR_ADVISOR_VEHICLE_LOST, v);
		} else if (v->GetNumOrders() < 2) {
			add(no_orders, STR_ADVISOR_VEHICLE_ORDERS, v);
		} else if (v->max_age > 0 && v->age >= v->max_age) {
			add(old, STR_ADVISOR_VEHICLE_OLD, v);
		} else if (v->economy_age.base() > 2 * EconomyTime::DAYS_IN_YEAR && v->GetDisplayProfitLastYear() < 0) {
			add(losing, STR_ADVISOR_VEHICLE_LOSES, v, -v->GetDisplayProfitLastYear());
		} else if (_settings_game.difficulty.vehicle_breakdowns != VehicleBreakdowns::None && v->breakdowns_since_last_service >= 3) {
			add(unreliable, STR_ADVISOR_VEHICLE_SERVICE, v);
		}
	}
}

/** Look for stations that could do better. */
static void AddStationAdvice(Report &report)
{
	struct Problem {
		int value; ///< To compare it with others.
		ReportLine line; ///< What to tell.
	};
	std::vector<Problem> problems;

	for (const Station *st : Station::Iterate()) {
		if (st->owner != _local_company) continue;

		if (st->facilities.Test(StationFacility::Train)) {
			uint waiting = 0;
			for (const Train *v : Train::Iterate()) {
				if (v->IsFrontEngine() && v->owner == _local_company && IsWaitingForPlatform(v, st->index)) waiting++;
			}
			if (waiting >= 2) {
				problems.push_back({static_cast<int>(1000 + waiting), {.text = GetString(STR_ADVISOR_STATION_QUEUE, st->index, waiting), .target = st->index, .heading = true}});
			}
		}

		for (const CargoSpec *cs : CargoSpec::Iterate()) {
			const GoodsEntry &ge = st->goods[cs->Index()];
			if (!ge.HasRating()) continue;
			int percentage = ToPercentage(ge.rating);
			if (percentage >= 50) continue;
			std::string advice = GetRatingAdvice(GetStationRating(st, cs, &ge), st, cs->Index());
			if (advice.empty()) continue;
			/* Much waiting cargo makes it more worthwhile. */
			int value = 100 - percentage + std::min<int>(ge.AvailableCount() / 10, 200);
			problems.push_back({value, {.text = GetString(STR_ADVISOR_STATION_RATING, st->index, cs->name, percentage, advice), .target = st->index, .heading = true}});
		}
	}

	std::ranges::sort(problems, std::greater{}, &Problem::value);
	if (problems.size() > 2 * MAX_SAME_ADVICE) problems.resize(2 * MAX_SAME_ADVICE);
	for (Problem &p : problems) report.push_back(std::move(p.line));
}

/** Collect all suggestions for the company of the player. */
static Report GetAdvice()
{
	Report report;
	const Company *c = Company::GetIfValid(_local_company);
	if (c != nullptr) {
		AddTroubleAdvice(report);
		AddVehicleAdvice(report);
		AddStationAdvice(report);
	}
	AddIndustryAdvice(report);
	if (c != nullptr && c->current_loan > 0 && c->money > c->current_loan * 2) {
		report.push_back({.text = GetString(STR_ADVISOR_LOAN, c->current_loan), .heading = true});
	}
	if (report.empty()) report.push_back({.text = GetString(STR_ADVISOR_NOTHING), .heading = true});
	return report;
}

/** Window that shows a report. */
struct ReportWindow : Window {
	Report report; ///< What is shown.
	Scrollbar *vscroll = nullptr; ///< Scrollbar, in pixels.

	ReportWindow(WindowDesc &desc) : Window(desc) {}

	/** Prepare the window; to be called by the constructors. */
	void Init(WindowNumber number)
	{
		/* On a phone the newspaper would cover this. */
		if (UsePhoneInterface()) CloseWindowById(WindowClass::News, 0);
		this->CreateNestedTree();
		this->vscroll = this->GetScrollbar(WID_AD_SCROLLBAR);
		this->FinishInitNested(number);
		this->Layout();
	}

	int GetBarHeight() const { return GetCharacterHeight(FontSize::Normal) / 2; }

	/** Determine the positions of the lines. */
	void Layout()
	{
		if (this->vscroll == nullptr) return;
		const NWidgetBase *nwid = this->GetWidget<NWidgetBase>(WID_AD_LIST);
		int width = nwid->current_x - WidgetDimensions::scaled.framerect.Horizontal();
		int y = 0;
		for (ReportLine &line : this->report) {
			if (line.heading && y > 0) y += WidgetDimensions::scaled.vsep_wide;
			line.top = y;
			line.height = GetStringHeight(line.text, width);
			if (line.bar.has_value()) line.height += this->GetBarHeight() + WidgetDimensions::scaled.vsep_normal;
			/* Make sure a finger can hit it. */
			if (line.target.index() != 0) line.height = std::max<int>(line.height, TouchDp(26));
			y += line.height + WidgetDimensions::scaled.vsep_normal;
		}
		this->vscroll->SetStepSize(GetCharacterHeight(FontSize::Normal));
		this->vscroll->SetCount(y);
		this->vscroll->SetCapacity(std::max<int>(1, nwid->current_y - WidgetDimensions::scaled.framerect.Vertical()));
		this->SetDirty();
	}

	void SetReport(Report &&report)
	{
		this->report = std::move(report);
		this->Layout();
	}

	void OnResize() override
	{
		this->Layout();
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, Dimension &resize) override
	{
		if (widget != WID_AD_LIST) return;
		size.width = std::max<uint>(size.width, ScaleGUITrad(280));
		size.height = std::max<uint>(size.height, ScaleGUITrad(100));
		resize = {1, 1};
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (widget != WID_AD_LIST) return;

		Rect ir = r.Shrink(WidgetDimensions::scaled.framerect);
		DrawPixelInfo tmp_dpi;
		if (!FillDrawPixelInfo(&tmp_dpi, ir)) return;
		AutoRestoreBackup dpi_backup(_cur_dpi, &tmp_dpi);

		int offset = static_cast<int>(this->vscroll->GetPosition());
		for (const ReportLine &line : this->report) {
			Rect lr{0, line.top - offset, ir.Width() - 1, line.top + line.height - 1 - offset};
			if (lr.bottom < 0 || lr.top >= ir.Height()) continue;
			DrawStringMultiLine(lr, line.text);

			if (!line.bar.has_value()) continue;
			Rect br = lr.WithHeight(this->GetBarHeight(), true);
			int percentage = Clamp(*line.bar, 0, 100);
			GfxFillRect(br, PC_BLACK);
			br = br.Shrink(WidgetDimensions::scaled.bevel);
			br.right = br.left + br.Width() * percentage / 100 - 1;
			if (br.right >= br.left) GfxFillRect(br, percentage >= 60 ? PC_GREEN : percentage >= 40 ? PC_YELLOW : PC_RED);
		}
	}

	void OnClick(Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		if (widget != WID_AD_LIST) return;
		const NWidgetBase *nwid = this->GetWidget<NWidgetBase>(WID_AD_LIST);
		int y = pt.y - nwid->pos_y - WidgetDimensions::scaled.framerect.top + static_cast<int>(this->vscroll->GetPosition());
		auto it = std::ranges::find_if(this->report, [y](const ReportLine &line) { return IsInsideBS(y, line.top, line.height); });
		if (it == this->report.end()) return;

		/* What the line is about may be gone by now. */
		if (const StationID *station = std::get_if<StationID>(&it->target); station != nullptr) {
			if (!Station::IsValidID(*station)) return;
			ScrollMainWindowToTile(Station::Get(*station)->xy);
			ShowStationReport(*station);
		} else if (const VehicleID *vehicle = std::get_if<VehicleID>(&it->target); vehicle != nullptr) {
			const Vehicle *v = Vehicle::GetIfValid(*vehicle);
			if (v == nullptr || !v->IsPrimaryVehicle()) return;
			ScrollMainWindowTo(v->x_pos, v->y_pos, v->z_pos);
			ShowVehicleViewWindow(v);
		} else if (const IndustryID *industry = std::get_if<IndustryID>(&it->target); industry != nullptr) {
			if (!Industry::IsValidID(*industry)) return;
			ScrollMainWindowToTile(Industry::Get(*industry)->location.GetCentreTile());
			extern void ShowIndustryViewWindow(IndustryID industry);
			ShowIndustryViewWindow(*industry);
		} else if (const TileIndex *track = std::get_if<TileIndex>(&it->target); track != nullptr) {
			ScrollMainWindowToTile(*track);
			ShowTrainPlanner(*track);
		} else if (const OvertakingPlan *lane = std::get_if<OvertakingPlan>(&it->target); lane != nullptr) {
			ShowOvertakingWindow(*lane);
		} else if (const TrainRoute *route = std::get_if<TrainRoute>(&it->target); route != nullptr) {
			auto train = std::ranges::find_if(route->trains, [](VehicleID id) { return Train::IsValidID(id); });
			if (train != route->trains.end()) ShowRouteWindow(*train);
		} else if (const Trouble *trouble = std::get_if<Trouble>(&it->target); trouble != nullptr) {
			if (trouble->train != VehicleID::Invalid()) {
				ShowTroubleWindow(trouble->train);
			} else {
				ShowTroubleWindow(trouble->station);
			}
		}
	}
};

/** Window with suggestions; it only looks for them when asked. */
struct AdvisorWindow : ReportWindow {
	OvertakingPlanner lanes; ///< Looks for places where fast trains should pass slow ones.
	bool looking = false; ///< Whether it still does.

	AdvisorWindow(WindowDesc &desc) : ReportWindow(desc)
	{
		this->Init(0);
		this->Look();
	}

	/** Look for everything again. */
	void Look()
	{
		this->SetReport(GetAdvice());
		this->lanes.Start();
		this->looking = true;
		this->ReplaceNothing(STR_ADVISOR_NOTHING, STR_ADVISOR_LOOKING);
	}

	/** Change the only line when there is no suggestion. */
	void ReplaceNothing(StringID from, StringID to)
	{
		if (this->report.size() != 1 || this->report.front().text != GetString(from)) return;
		this->report.front().text = GetString(to);
		this->Layout();
		this->SetDirty();
	}

	/** The search for a second track takes longer than the rest. */
	void OnRealtimeTick([[maybe_unused]] uint delta_ms) override
	{
		if (!this->looking || !this->lanes.Step(std::chrono::milliseconds(8))) return;
		this->looking = false;
		this->ReplaceNothing(STR_ADVISOR_LOOKING, STR_ADVISOR_NOTHING);
		if (!this->lanes.GetPlan().has_value()) return;
		const OvertakingPlan &plan = *this->lanes.GetPlan();
		if (!Train::IsValidID(plan.fast) || !Train::IsValidID(plan.slow)) return;
		Report report = std::move(this->report);
		std::erase_if(report, [](const ReportLine &line) { return line.text == GetString(STR_ADVISOR_NOTHING); });
		report.insert(report.begin(), {.text = GetString(STR_ADVISOR_OVERTAKING, plan.fast, plan.slow), .target = plan, .heading = true});
		this->SetReport(std::move(report));
		this->SetDirty();
	}

	void OnClick(Point pt, WidgetID widget, int click_count) override
	{
		if (widget == WID_AD_REFRESH) {
			this->Look();
			return;
		}
		this->ReportWindow::OnClick(pt, widget, click_count);
	}
};

/** List the routes of all trains of the player. */
static Report GetRouteReport()
{
	Report report;
	for (TrainRoute &route : GetTrainRoutes(_local_company)) {
		std::string name{Station::Get(route.stations.front())->GetCachedName()};
		if (route.stations.size() > 1) name += " - " + std::string{Station::Get(route.stations[route.stations.size() / 2])->GetCachedName()};
		std::string text = GetString(STR_ROUTE_LIST_ITEM, name, route.stations.size(), route.trains.size(), route.profit);
		report.push_back({.text = std::move(text), .target = std::move(route), .heading = true});
	}
	if (report.empty()) report.push_back({.text = GetString(STR_ROUTE_LIST_NOTHING), .heading = true});
	return report;
}

/** Window with the routes of all trains. */
struct RouteListWindow : ReportWindow {
	RouteListWindow(WindowDesc &desc) : ReportWindow(desc)
	{
		this->Init(1);
		this->SetReport(GetRouteReport());
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		if (widget == WID_AD_CAPTION) return GetString(STR_ROUTE_LIST_CAPTION);
		return this->Window::GetWidgetString(widget, stringid);
	}

	const IntervalTimer<TimerWindow> refresh_interval = {std::chrono::seconds(3), [this](auto) {
		this->SetReport(GetRouteReport());
	}};
};

/** Window with the report about a station. */
struct StationReportWindow : ReportWindow {
	StationReportWindow(WindowDesc &desc, WindowNumber number) : ReportWindow(desc)
	{
		this->Init(number);
		this->SetReport(GetStationReport(Station::Get(number)));
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		if (widget == WID_AD_CAPTION) return GetString(STR_STATION_REPORT_CAPTION, this->window_number);
		return this->Window::GetWidgetString(widget, stringid);
	}

	const IntervalTimer<TimerWindow> refresh_interval = {std::chrono::seconds(3), [this](auto) {
		this->SetReport(GetStationReport(Station::Get(this->window_number)));
	}};
};

static constexpr std::initializer_list<NWidgetPart> _nested_advisor_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Grey),
		NWidget(WWT_CAPTION, Colours::Grey, WID_AD_CAPTION), SetStringTip(STR_ADVISOR_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_STICKYBOX, Colours::Grey),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PANEL, Colours::Grey, WID_AD_LIST), SetScrollbar(WID_AD_SCROLLBAR), SetToolTip(STR_ADVISOR_LIST_TOOLTIP), SetFill(1, 1), SetResize(1, 1), EndContainer(),
		NWidget(NWID_VSCROLLBAR, Colours::Grey, WID_AD_SCROLLBAR),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_AD_REFRESH), SetFill(1, 1), SetResize(1, 0), SetStringTip(STR_ADVISOR_REFRESH, STR_ADVISOR_REFRESH_TOOLTIP),
		NWidget(WWT_RESIZEBOX, Colours::Grey),
	EndContainer(),
};

/** Window definition for the suggestions. */
static WindowDesc _advisor_desc(
	WindowPosition::Automatic, "advisor", 320, 190,
	WindowClass::Advisor, WindowClass::None,
	{},
	_nested_advisor_widgets
);

static constexpr std::initializer_list<NWidgetPart> _nested_station_report_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Grey),
		NWidget(WWT_CAPTION, Colours::Grey, WID_AD_CAPTION), SetToolTip(STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_STICKYBOX, Colours::Grey),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PANEL, Colours::Grey, WID_AD_LIST), SetScrollbar(WID_AD_SCROLLBAR), SetFill(1, 1), SetResize(1, 1), EndContainer(),
		NWidget(NWID_VERTICAL),
			NWidget(NWID_VSCROLLBAR, Colours::Grey, WID_AD_SCROLLBAR),
			NWidget(WWT_RESIZEBOX, Colours::Grey),
		EndContainer(),
	EndContainer(),
};

/** Window definition for the report about a station. */
static WindowDesc _station_report_desc(
	WindowPosition::Automatic, "station_report", 320, 200,
	WindowClass::StationReport, WindowClass::None,
	{},
	_nested_station_report_widgets
);

/** Window definition for the routes. */
static WindowDesc _route_list_desc(
	WindowPosition::Automatic, "route_list", 320, 190,
	WindowClass::Advisor, WindowClass::None,
	{},
	_nested_station_report_widgets
);

/** Show the routes of all trains of the player. */
void ShowRouteList()
{
	CloseWindowById(WindowClass::Advisor, 1);
	new RouteListWindow(_route_list_desc);
}

/** Look for things to improve, and show them. */
void ShowAdvisor()
{
	CloseWindowById(WindowClass::Advisor, 0);
	new AdvisorWindow(_advisor_desc);
}

/**
 * Show how well a station does, and why.
 * @param station The station.
 */
void ShowStationReport(StationID station)
{
	AllocateWindowDescFront<StationReportWindow>(_station_report_desc, station);
}
