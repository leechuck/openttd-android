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

/** Whether this is a station that is not beside a line. */
bool RailDesignSpec::IsStation() const
{
	switch (this->type) {
		case RailDesignType::PassingLoop: case RailDesignType::Junction: case RailDesignType::Depot: case RailDesignType::SidePlatform: return false;
		default: return this->type < RailDesignType::End;
	}
}

/** Whether this is a large station that only exists with one number of platforms. */
bool RailDesignSpec::IsFixed() const
{
	return this->type == RailDesignType::GiantTerminus || this->type == RailDesignType::CompactTerminus || this->type == RailDesignType::TwoWayRoRo;
}

/** Whether a line with a track for each direction can end here. */
bool RailDesignSpec::IsRouteEnd() const
{
	return this->IsStation() && this->type != RailDesignType::DriveThrough && this->type != RailDesignType::TwoWayRoRo;
}

/** Whether the number of platforms can be chosen. */
bool RailDesignSpec::HasTracks() const
{
	return this->IsStation() && this->type != RailDesignType::TerminusBridge && !this->IsFixed();
}

/** Get the number of platforms, as not all layouts are possible with every number. */
uint8_t RailDesignSpec::GetTracks() const
{
	if (this->IsFixed()) return FIXED_TRACKS;
	switch (this->type) {
		case RailDesignType::TerminusBridge: return 2;
		case RailDesignType::LargeTerminus: return std::max<uint8_t>(4, Align(this->tracks, 2));
		default: return this->tracks;
	}
}

/**
 * Choose the next possible number of platforms.
 * @param change 1 for more, -1 for less.
 * @return Whether there is one.
 */
bool RailDesignSpec::ChangeTracks(int change)
{
	if (!this->HasTracks()) return false;
	const bool pairs = this->type == RailDesignType::LargeTerminus;
	int wanted = this->GetTracks() + change * (pairs ? 2 : 1);
	if (!IsInsideMM(wanted, pairs ? 4 : 1, MAX_TRACKS + 1)) return false;
	this->tracks = static_cast<uint8_t>(wanted);
	return true;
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

/** Difference of the position for each direction. */
static constexpr std::pair<int, int> OFFSETS[] = {{-1, 0}, {0, 1}, {1, 0}, {0, -1}};

/**
 * Find where a train comes to.
 * @param tile Where it is.
 * @param dir The side on which it leaves the tile.
 * @return The next tile, maybe at the other end of a bridge, or \c nullptr when it leaves the layout.
 */
const RailDesignTile *RailDesign::FindNext(const RailDesignTile &tile, DiagDirection dir) const
{
	auto [dx, dy] = OFFSETS[to_underlying(dir)];
	if (tile.bridge != dir) return this->Find(tile.x + dx, tile.y + dy);
	for (const RailDesignBridge &b : this->bridges) {
		if (b.x1 == tile.x && b.y1 == tile.y) return this->Find(b.x2, b.y2);
		if (b.x2 == tile.x && b.y2 == tile.y) return this->Find(b.x1, b.y1);
	}
	NOT_REACHED();
}

/**
 * Get how far it is from a connection to the nearest platform.
 * @param port The connection.
 * @return The number of tiles in between, without those of bridges.
 */
uint RailDesign::GetPlatformDistance(const RailDesignPort &port) const
{
	using Position = std::pair<const RailDesignTile *, DiagDirection>; // Tile, and the side where the train came in.
	std::vector<Position> todo{{this->Find(port.x, port.y), port.side}};
	std::set<Position> seen{todo.front()};
	for (uint distance = 0; !todo.empty(); distance++) {
		std::vector<Position> next;
		for (auto [tile, side] : todo) {
			if (tile->platform) return distance;
			for (Trackdir td : DiagdirReachesTrackdirs(ReverseDiagDir(side)) & TrackBitsToTrackdirBits(tile->tracks)) {
				DiagDirection exit = TrackdirToExitdir(td);
				Position p{this->FindNext(*tile, exit), ReverseDiagDir(exit)};
				if (p.first != nullptr && seen.insert(p).second) next.push_back(p);
			}
		}
		todo = std::move(next);
	}
	return 0;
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
		enum class Kind : uint8_t { Track, Platform, Signal, Depot, Bridge } kind; ///< What it is.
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

	/** Bridge along the line, from one end to the other. */
	void Bridge(int x1, int x2, int y)
	{
		this->Add({x1, y, NE, SW, Piece::Kind::Bridge});
		this->Add({x2, y, SW, NE, Piece::Kind::Bridge});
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
	 * @param bays Number of tracks to wait before the platforms.
	 * @param long_exit Whether there is to be room for a waiting train behind each platform.
	 * @return The last column.
	 */
	int ThroughStation(int y, int dy, int tracks, int length, bool waiting, int bays = 0, bool long_exit = false)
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
		if (bays > 0) {
			int signal = fan + bays - 1 + length;
			for (int i = 0; i < bays; i++) {
				int row = y + i * dy;
				if (i > 0) this->Shift(fan + i - 1, row - dy, dy);
				this->Line(fan + i, signal - 1, row);
				this->Signal(signal, row, SW);
				this->Line(signal + 1, signal + bays - i - 1, row);
				if (i > 0) this->Shift(signal + bays - i, row, -dy);
			}
			this->Line(signal + bays, signal + bays, y);
			fan = signal + bays + 1;
		}
		int platform = fan + tracks - 1;
		int join = platform + length + 1 + (long_exit ? length + 1 : 0); // Where the tracks start to come together.
		int end = join + tracks - 1;

		for (int i = 0; i < tracks; i++) {
			int row = y + i * dy;
			if (i > 0) this->Shift(fan + i - 1, row - dy, dy);
			this->Line(fan + i, platform - 1, row);
			this->Platform(platform, row, length);
			this->Signal(platform + length, row, SW);
			if (long_exit) {
				this->Line(platform + length + 1, join - 2, row);
				this->Signal(join - 1, row, SW);
			}
			this->Line(join, end - i - 1, row);
			if (i > 0) this->Shift(end - i, row, -dy);
		}

		this->Line(end, end + extra - 1, y);
		this->Signal(end + extra, y, SW);
		return end + extra;
	}

	void RoRoLoop(int tracks, int length)
	{
		int turn = this->ThroughStation(0, -1, tracks, length, false) + 1;
		/* With a straight piece in between, as some trains can't turn by 90 degrees. */
		this->Add({turn, 0, NE, SE, Piece::Kind::Track});
		this->Add({turn, 1, NW, SE, Piece::Kind::Track});
		this->Add({turn, 2, NW, NE, Piece::Kind::Track});
		this->Line(1, turn - 1, 2);
		this->Signal(0, 2, NE);
	}

	/** Two platforms. Trains to the lower one go over those that leave the upper one. */
	void TerminusBridge(int length)
	{
		this->Signal(0, 0, SW);
		this->Line(1, 4, 0);
		this->Shift(1, 0, 1);
		this->Shift(2, 1, 1);
		this->Bridge(3, 5, 2);
		this->Shift(5, 0, 1);

		this->Line(5, 6, 1);
		this->Add({4, 1, SW, SE, Piece::Kind::Track});
		this->Add({4, 2, NW, SE, Piece::Kind::Track});
		this->Add({4, 3, NW, NE, Piece::Kind::Track});

		this->Line(6, 6, 2);
		this->Add({6, 2, SW, SE, Piece::Kind::Track});
		this->Add({6, 3, NW, NE, Piece::Kind::Track});
		this->Line(1, 5, 3);
		this->Signal(0, 3, NE);

		for (int row : {1, 2}) {
			this->Signal(7, row, NE, SignalType::Path);
			this->Platform(8, row, length);
		}
	}

	/** Pairs of platforms. Each has a way in and a way out, and the way out goes over the entrance to the next ones. */
	void LargeTerminus(int pairs, int length)
	{
		static constexpr int OUT = 1, IN = 3; // Columns of the tracks along all pairs.
		this->Signal(0, 0, SW);
		this->Signal(0, 1, NE);
		this->Line(1, IN - 1, 0);

		for (int i = 0; i < pairs; i++) {
			const int in = 2 * i, out = in + 1;
			const bool last = i == pairs - 1;
			if (i == 0) {
				this->Line(IN, IN, in);
				if (!last) this->Add({IN, in, NE, SE, Piece::Kind::Track});
				this->Line(OUT, OUT, out);
				if (!last) this->Add({OUT, out, SE, NE, Piece::Kind::Track});
			} else {
				this->Add({IN, in, NW, SW, Piece::Kind::Track});
				if (!last) this->Add({IN, in, NW, SE, Piece::Kind::Track});
				this->Add({OUT, in, SE, NW, Piece::Kind::Track});
				this->Add({OUT, out, SW, NW, Piece::Kind::Track});
				if (!last) this->Add({OUT, out, SE, NW, Piece::Kind::Track});
			}
			if (last) {
				this->Line(IN - 1, IN + 1, out);
			} else {
				this->Bridge(IN - 1, IN + 1, out);
				this->Add({IN, out, NW, SE, Piece::Kind::Track});
			}

			const int cross = IN + 2; // Between the two tracks.
			this->Line(IN + 1, cross + 1, in);
			this->Line(cross, cross + 1, out);
			this->Shift(cross, in, 1);
			this->Add({cross + 1, in, SW, SE, Piece::Kind::Track});
			this->Add({cross + 1, out, NW, NE, Piece::Kind::Track});
			for (int row : {in, out}) {
				this->Signal(cross + 2, row, NE, SignalType::Path);
				this->Platform(cross + 3, row, length);
			}
		}
	}

	/**
	 * One end of a station with twelve platforms, after the "high throughput ro-ro station" of the wiki.
	 * There is a way in and a way out for all platforms, which only cross on bridges.
	 * @param x Column next to the platforms.
	 * @param sw Whether this is the south-western end, or else the north-eastern one.
	 */
	void TwelvePlatformsEnd(int x, bool sw)
	{
		/* Drawn as the south-western end, with column 0 next to the platforms; the other one is the same turned around. */
		auto add = [&](int u, int v, DiagDirection from, DiagDirection to, Piece::Kind kind = Piece::Kind::Track, SignalType signal = SignalType::PathOneWay) {
			if (sw) {
				this->Add({x + u, v, from, to, kind, signal});
			} else {
				this->Add({x - u, RailDesignSpec::FIXED_TRACKS - 1 - v, ReverseDiagDir(from), ReverseDiagDir(to), kind, signal});
			}
		};
		auto line = [&](int u1, int u2, int v) {
			for (int u = u1; u <= u2; u++) add(u, v, NE, SW);
		};
		auto bridge = [&](int u, int v) {
			add(u, v, NE, SW, Piece::Kind::Bridge);
			add(u + 3, v, SW, NE, Piece::Kind::Bridge);
		};
		/* Diagonal tracks away from the platforms, to higher or lower rows. */
		auto down = [&](int u, int v, int count) {
			for (int i = 0; i < count; i++) {
				add(u + i, v + i, NE, SE);
				add(u + i, v + i + 1, NW, SW);
			}
		};
		auto up = [&](int u, int v, int count) {
			for (int i = 0; i < count; i++) {
				add(u + i, v - i, NE, NW);
				add(u + i, v - i - 1, SE, SW);
			}
		};

		for (int v = 0; v < RailDesignSpec::FIXED_TRACKS; v++) {
			add(0, v, NE, SW);
			add(0, v, NE, SW, Piece::Kind::Signal, SignalType::Path);
		}

		down(6, 0, 6); // Way in to the upper rows.
		up(6, 11, 5); // Way in to the lower rows.
		down(2, 0, 5); // Way out of the upper rows.
		up(3, 11, 6); // Way out of the lower rows.

		line(1, 5, 0);
		line(1, 6, 1);
		line(1, 1, 2);
		bridge(2, 2);
		line(6, 7, 2);
		line(1, 4, 3);
		line(1, 3, 4);
		bridge(4, 4);
		line(8, 9, 4);
		line(1, 8, 5);
		bridge(9, 5);
		line(1, 5, 6);
		bridge(6, 6);
		line(10, 12, 6);
		line(1, 6, 7);
		line(1, 3, 8);
		bridge(4, 8);
		line(8, 8, 8);
		line(1, 4, 9);
		line(1, 1, 10);
		bridge(2, 10);
		line(6, 6, 10);
		line(1, 5, 11);

		/* From one platform of a pair to the track of the other. */
		for (auto [u, v] : {std::pair{1, 2}, {3, 4}, {5, 6}, {3, 8}, {1, 10}}) {
			add(u, v, SW, SE);
			add(u, v, NE, SE);
			add(u, v + 1, NW, NE);
			add(u, v + 1, NW, SW);
		}

		add(13, 5, NE, SW);
		add(13, 5, NE, SW, Piece::Kind::Signal);
		add(13, 6, SW, NE);
		add(13, 6, SW, NE, Piece::Kind::Signal);
	}

	void GiantTerminus(int length)
	{
		this->TwelvePlatformsEnd(13, false);
		for (int v = 0; v < RailDesignSpec::FIXED_TRACKS; v++) this->Platform(14, v, length);
	}

	void TwoWayRoRo(int length)
	{
		this->GiantTerminus(length);
		this->TwelvePlatformsEnd(14 + length, true);
	}

	/** After the "compact terminus" of the wiki, but with one track in and one out, which split in two. */
	void CompactTerminus(int length)
	{
		static constexpr int LAST = RailDesignSpec::FIXED_TRACKS - 1, FIRST = -5; // Rows.
		const int x = length; // Next to the platforms.
		const int out1 = x + 3, out2 = x + 4, in1 = x + 7, in2 = x + 8;
		auto along = [&](int column, int y1, int y2) {
			for (int y = y1; y <= y2; y++) this->Add({column, y, NW, SE, Piece::Kind::Track});
		};
		for (int in = 0; in < LAST; in += 2) {
			const int out = in + 1;
			for (int row : {in, out}) {
				this->Platform(0, row, length);
				this->Signal(x, row, SW, SignalType::Path);
				this->Line(x + 1, x + 1, row);
			}
			this->Add({x + 1, in, SW, SE, Piece::Kind::Track});
			this->Add({x + 1, in, NE, SE, Piece::Kind::Track});
			this->Add({x + 1, out, NW, NE, Piece::Kind::Track});
			this->Add({x + 1, out, NW, SW, Piece::Kind::Track});

			this->Bridge(x + 2, x + 5, in);
			this->Add({x + 6, in, NE, NW, Piece::Kind::Track});
			this->Add({x + 6, in - 1, SE, SW, Piece::Kind::Track});
			this->Add({in1, in - 1, NE, NW, Piece::Kind::Track});
			this->Add({in1, in - 2, SE, SW, Piece::Kind::Track});
			this->Add({in2, in - 2, NE, NW, Piece::Kind::Track});

			this->Line(x + 2, x + 2, out);
			this->Add({out1, out, NE, NW, Piece::Kind::Track});
			this->Add({out1, in, SE, SW, Piece::Kind::Track});
			this->Add({out2, in, NE, NW, Piece::Kind::Track});
		}
		along(out1, FIRST, LAST - 1);
		along(out2, 0, LAST - 2);
		along(in1, FIRST + 2, LAST - 3);
		along(in2, FIRST, LAST - 4);

		this->Add({out2, -1, SE, NE, Piece::Kind::Track});
		this->Add({out1, -1, SW, NW, Piece::Kind::Track});
		this->Add({in2, FIRST + 1, NW, NE, Piece::Kind::Track});
		this->Add({in1, FIRST + 1, SW, SE, Piece::Kind::Track});
		this->Signal(out1, FIRST, NW);
		this->Signal(in2, FIRST, SE);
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
			case RailDesignType::TerminusBridge: this->TerminusBridge(spec.length); break;
			case RailDesignType::LargeTerminus: this->LargeTerminus(spec.GetTracks() / 2, spec.length); break;
			case RailDesignType::RoRoLongExit: this->ThroughStation(0, 1, spec.tracks, spec.length, false, 0, true); break;
			case RailDesignType::RoRoBay: this->ThroughStation(0, 1, spec.tracks, spec.length, false, std::max(2, (spec.tracks + 1) / 2)); break;
			case RailDesignType::GiantTerminus: this->GiantTerminus(spec.length); break;
			case RailDesignType::CompactTerminus: this->CompactTerminus(spec.length); break;
			case RailDesignType::TwoWayRoRo: this->TwoWayRoRo(spec.length); break;
			case RailDesignType::RoRoLoop: this->RoRoLoop(spec.tracks, spec.length); break;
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
			if (p.kind == Piece::Kind::Bridge) tile.bridge = p.to;
			if (p.kind == Piece::Kind::Signal) tile.signals.push_back({TrackExitdirToTrackdir(track, p.to), p.signal});
		}
		for (auto &it : tiles) design.tiles.push_back(std::move(it.second));
		for (const RailDesignTile &tile : design.tiles) {
			if (tile.bridge != SW && tile.bridge != SE) continue;
			/* The other end is the next one in this direction. */
			auto [dx, dy] = OFFSETS[to_underlying(tile.bridge)];
			int x = tile.x + dx, y = tile.y + dy;
			for (const RailDesignTile *t; (t = design.Find(x, y)) == nullptr || t->bridge != ReverseDiagDir(tile.bridge);) {
				x += dx;
				y += dy;
			}
			design.bridges.push_back({tile.x, tile.y, x, y});
		}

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
				if (tile.bridge == side) continue;
				auto [dx, dy] = OFFSETS[to_underlying(side)];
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
