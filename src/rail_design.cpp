/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_design.cpp Ready-made layouts of stations and junctions, after the examples in the wiki. */

#include "stdafx.h"
#include "rail_design.h"
#include "direction_func.h"
#include "track_func.h"

#include "safeguards.h"

/** Whether this can be built. */
bool RailDesignSpec::IsValid() const
{
	return this->type < RailDesignType::End && this->rotation < 4 &&
		IsInsideMM(this->tracks, 1, MAX_TRACKS + 1) && IsInsideMM(this->length, 1, MAX_LENGTH + 1);
}

/** Whether the number of platforms can be chosen. */
bool RailDesignSpec::HasTracks() const
{
	return this->type <= RailDesignType::DriveThrough;
}

/** Whether the length of the trains matters. */
bool RailDesignSpec::HasLength() const
{
	return this->type != RailDesignType::Depot;
}

/**
 * Find the contents of a tile.
 * @param x X offset from the northern corner.
 * @param y Y offset from the northern corner.
 * @return The tile, or \c nullptr when nothing gets built there.
 */
const RailDesignTile *RailDesign::Find(int x, int y) const
{
	auto it = std::ranges::find_if(this->tiles, [x, y](const RailDesignTile &t) { return t.x == x && t.y == y; });
	return it == this->tiles.end() ? nullptr : &*it;
}

/**
 * Get the track between two sides of a tile.
 * @param a The one side.
 * @param b The other side.
 * @return The track.
 */
static Track GetTrackBetween(DiagDirection a, DiagDirection b)
{
	static const Track tracks[4][4] = {
		/*  NE             SE             SW             NW */
		{Track::Invalid, Track::Right,   Track::X,       Track::Upper},   // NE
		{Track::Right,   Track::Invalid, Track::Lower,   Track::Y},       // SE
		{Track::X,       Track::Lower,   Track::Invalid, Track::Left},    // SW
		{Track::Upper,   Track::Y,       Track::Left,    Track::Invalid}, // NW
	};
	return tracks[to_underlying(a)][to_underlying(b)];
}

/**
 * Draws a layout as if the line goes along the X axis. The trains keep to the
 * right, i.e. on a double track those towards the south-west use the lower Y.
 */
class RailDesignBuilder {
	using enum DiagDirection;

	/** Piece of track, or the signal on it. */
	struct Piece {
		int x; ///< X offset.
		int y; ///< Y offset.
		DiagDirection from; ///< Side of the tile where the track starts.
		DiagDirection to; ///< Side of the tile where the track ends.
		enum class Kind : uint8_t { Track, Platform, Signal, Depot } kind; ///< What it is.
		SignalType signal = SignalType::PathOneWay; ///< Type of the signal.
	};

	std::vector<Piece> pieces; ///< All that was drawn.
	int mirror = -1; ///< When not negative, draw the mirror image of a layout with this width.

	void Add(Piece p)
	{
		if (this->mirror >= 0) {
			auto swap = [](DiagDirection d) { return DiagDirToAxis(d) == Axis::X ? ReverseDiagDir(d) : d; };
			p.x = this->mirror - 1 - p.x;
			p.from = swap(p.from);
			p.to = swap(p.to);
		}
		this->pieces.push_back(p);
	}

	/** Straight track from \a x1 up to and including \a x2. */
	void Line(int x1, int x2, int y)
	{
		for (int x = x1; x <= x2; x++) this->Add({x, y, NE, SW, Piece::Kind::Track});
	}

	/** Track that goes to the neighbouring row, while going south-west. */
	void Shift(int x, int y, int dy)
	{
		this->Add({x, y, NE, dy > 0 ? SE : NW, Piece::Kind::Track});
		this->Add({x, y + dy, dy > 0 ? NW : SE, SW, Piece::Kind::Track});
	}

	/** Straight track with a signal for the trains towards \a to. */
	void Signal(int x, int y, DiagDirection to, SignalType type = SignalType::PathOneWay)
	{
		this->Add({x, y, ReverseDiagDir(to), to, Piece::Kind::Track});
		this->Add({x, y, ReverseDiagDir(to), to, Piece::Kind::Signal, type});
	}

	void Platform(int x, int y, int length)
	{
		for (int i = 0; i < length; i++) this->Add({x + i, y, NE, SW, Piece::Kind::Platform});
	}

	/** Get the size along the line of #ThroughStation. */
	static int GetThroughStationWidth(int tracks, int length, bool waiting)
	{
		return 2 * (tracks + 1 + (waiting ? length : 0)) + length;
	}

	/**
	 * Platforms for trains going south-west.
	 * @param y Row of the line.
	 * @param dy Direction in which the platforms are added.
	 * @param tracks Number of platforms.
	 * @param length Length of the platforms.
	 * @param waiting Whether there is to be room for a waiting train at both sides.
	 */
	void ThroughStation(int y, int dy, int tracks, int length, bool waiting)
	{
		int extra = waiting ? length : 0;

		this->Signal(0, y, SW);
		this->Line(1, extra, y);
		if (waiting) {
			this->Signal(extra + 1, y, SW);
		} else {
			this->Line(1, 1, y);
		}

		int fan = extra + 2; // Where the tracks start to split.
		int platform = fan + tracks - 1;
		int join = platform + length + 1; // Where the tracks start to come together.
		int end = join + tracks - 1;

		for (int i = 0; i < tracks; i++) {
			int row = y + i * dy;
			if (i > 0) this->Shift(fan + i - 1, row - dy, dy);
			this->Line(fan + i, platform - 1, row);
			this->Platform(platform, row, length);
			this->Signal(platform + length, row, SW);
			this->Line(join, end - i - 1, row);
			if (i > 0) this->Shift(end - i, row, -dy);
		}

		this->Line(end, end + extra - 1, y);
		this->Signal(end + extra, y, SW);
	}

	void Terminus(int tracks, int length)
	{
		this->Signal(0, 0, SW);
		this->Signal(0, 1, NE);

		/* Between the two tracks of the line. */
		this->Line(1, 1, 0);
		this->Line(1, 1, 1);
		this->Line(2, 3, 0);
		if (tracks > 1) this->Shift(2, 0, 1); // To the second platform.
		this->Line(2, tracks > 1 ? 3 : 2, 1);
		this->Add({3, 0, SW, SE, Piece::Kind::Track}); // From the first platform.
		this->Add({3, 1, NW, NE, Piece::Kind::Track});

		int signal = 4 + std::max(0, tracks - 2);
		for (int i = 0; i < tracks; i++) {
			if (i > 1) this->Shift(2 + i, i - 1, 1);
			this->Line(i > 1 ? 3 + i : 4, signal - 1, i);
			this->Signal(signal, i, NE, SignalType::Path);
			this->Platform(signal + 1, i, length);
		}
	}

	void PassingLoop(int length)
	{
		int end = length + 3;
		this->Line(0, end + 1, 0);
		this->Shift(1, 0, 1);
		this->Line(2, end - 1, 1);
		this->Shift(end, 1, -1);
		this->Signal(end - 1, 0, SW);
		this->Signal(2, 1, NE);
	}

	void SidePlatform(int length)
	{
		int first = 2; // Column of the signals before the platform.
		int last = first + length + 1; // Column of the signals after the platform.
		int end = last + 1;
		this->Line(0, end + 1, 0);
		this->Shift(1, 0, 1);
		this->Platform(first + 1, 1, length);
		this->Shift(end, 1, -1);
		/* Trains come from both sides: they enter past the back of a signal, and wait at the one at the other side. */
		for (int y : {0, 1}) {
			this->Signal(first, y, NE, SignalType::Path);
			this->Signal(last, y, SW, SignalType::Path);
		}
	}

	void Junction(int length)
	{
		int in = length + 1; // Column of the trains from the branch.
		int out = in + 1; // Column of the trains to the branch.
		int end = out + length + 1;

		this->Line(0, end, 0);
		this->Line(0, end, 1);
		for (int y = 1; y <= length + 2; y++) {
			this->Add({in, y, SE, NW, Piece::Kind::Track});
			this->Add({out, y, NW, SE, Piece::Kind::Track});
		}

		this->Add({in, 1, SE, NE, Piece::Kind::Track});
		this->Add({in, 0, SE, SW, Piece::Kind::Track});
		this->Add({out, 0, NE, SE, Piece::Kind::Track});
		this->Add({out, 1, SW, SE, Piece::Kind::Track});

		/* Wait before the junction, but never on it. */
		this->Signal(in - 1, 0, SW);
		this->Signal(out + 1, 1, NE);
		this->Signal(in, 2, NW);
		this->Signal(end, 0, SW);
		this->Signal(0, 1, NE);
		this->Signal(out, length + 2, SE);
	}

	void Depot()
	{
		this->Line(0, 4, 0);
		this->Signal(0, 0, SW);
		this->Signal(4, 0, SW);
		this->Add({2, 0, NE, SE, Piece::Kind::Track});
		this->Add({2, 0, SE, SW, Piece::Kind::Track});
		this->Add({2, 1, SE, NW, Piece::Kind::Depot});
	}

	/** Turn a direction and position into the wanted orientation. */
	static void Transform(const RailDesignSpec &spec, Piece &p)
	{
		if (spec.flipped) {
			auto swap = [](DiagDirection d) { return DiagDirToAxis(d) == Axis::Y ? ReverseDiagDir(d) : d; };
			p.y = -p.y;
			p.from = swap(p.from);
			p.to = swap(p.to);
		}
		for (int i = 0; i < spec.rotation; i++) {
			p = {p.y, -p.x, ChangeDiagDir(p.from, DiagDirDiff::Right90), ChangeDiagDir(p.to, DiagDirDiff::Right90), p.kind, p.signal};
		}
	}

public:
	RailDesign Build(const RailDesignSpec &spec)
	{
		switch (spec.type) {
			case RailDesignType::Terminus: this->Terminus(spec.tracks, spec.length); break;
			case RailDesignType::RoRo: this->ThroughStation(0, 1, spec.tracks, spec.length, false); break;
			case RailDesignType::RoRoWaiting: this->ThroughStation(0, 1, spec.tracks, spec.length, true); break;
			case RailDesignType::DriveThrough:
				this->ThroughStation(-1, -1, spec.tracks, spec.length, false);
				this->mirror = GetThroughStationWidth(spec.tracks, spec.length, false);
				this->ThroughStation(0, 1, spec.tracks, spec.length, false);
				break;
			case RailDesignType::PassingLoop: this->PassingLoop(spec.length); break;
			case RailDesignType::Junction: this->Junction(spec.length); break;
			case RailDesignType::Depot: this->Depot(); break;
			case RailDesignType::SidePlatform: this->SidePlatform(spec.length); break;
			default: NOT_REACHED();
		}

		int min_x = INT_MAX;
		int min_y = INT_MAX;
		for (Piece &p : this->pieces) {
			Transform(spec, p);
			min_x = std::min(min_x, p.x);
			min_y = std::min(min_y, p.y);
		}

		RailDesign design;
		std::map<std::pair<int, int>, RailDesignTile> tiles;
		for (const Piece &p : this->pieces) {
			int x = p.x - min_x;
			int y = p.y - min_y;
			design.width = std::max(design.width, x + 1);
			design.height = std::max(design.height, y + 1);

			RailDesignTile &tile = tiles[{x, y}];
			tile.x = x;
			tile.y = y;
			if (p.kind == Piece::Kind::Depot) {
				tile.depot = p.to;
				continue;
			}

			Track track = GetTrackBetween(p.from, p.to);
			tile.tracks.Set(track);
			if (p.kind == Piece::Kind::Platform) tile.platform = true;
			if (p.kind == Piece::Kind::Signal) tile.signals.push_back({TrackExitdirToTrackdir(track, p.to), p.signal});
		}
		for (auto &it : tiles) design.tiles.push_back(std::move(it.second));

		this->FindPorts(design);
		return design;
	}

private:
	/** Whether a track of this tile ends at the given side. */
	static bool HasTrackAt(const RailDesignTile &tile, DiagDirection side)
	{
		if (tile.depot != DiagDirection::Invalid) return tile.depot == side;
		return tile.tracks.Any(DiagdirReachesTracks(ReverseDiagDir(side)));
	}

	/** Find all loose ends, except those of the platforms. They always start with a straight track. */
	static void FindPorts(RailDesign &design)
	{
		for (const RailDesignTile &tile : design.tiles) {
			if (tile.platform) continue;
			for (DiagDirection side : {NE, SE, SW, NW}) {
				if (!HasTrackAt(tile, side)) continue;
				static constexpr std::pair<int, int> offset[] = {{-1, 0}, {0, 1}, {1, 0}, {0, -1}};
				auto [dx, dy] = offset[to_underlying(side)];
				if (design.Find(tile.x + dx, tile.y + dy) != nullptr) continue;

				RailDesignPort port{tile.x, tile.y, side, true, true};
				/* Follow the track until the first signal, or until it splits. */
				const RailDesignTile *t = &tile;
				while (t != nullptr && t->tracks.Count() == 1) {
					if (!t->signals.empty()) {
						const RailDesignTile::Signal &signal = t->signals.front();
						if (signal.type == SignalType::PathOneWay) {
							port.exit = TrackdirToExitdir(signal.trackdir) == side;
							port.entrance = !port.exit;
						}
						break;
					}
					t = design.Find(t->x - dx, t->y - dy);
				}
				design.ports.push_back(port);
			}
		}
	}
};

/**
 * Get a ready-made layout.
 * @param spec The choices of the player.
 * @return What to build.
 */
RailDesign GetRailDesign(const RailDesignSpec &spec)
{
	assert(spec.IsValid());
	return RailDesignBuilder{}.Build(spec);
}
