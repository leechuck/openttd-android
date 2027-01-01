/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file view3d_mesh.cpp Builds the 3D models of the land, everything on it, and the vehicles. */

#include "stdafx.h"
#include "view3d.h"
#include "tilehighlight_func.h"
#include "aircraft.h"
#include "bridge_map.h"
#include "clear_map.h"
#include "company_base.h"
#include "company_func.h"
#include "effectvehicle_base.h"
#include "effectvehicle_func.h"
#include "industry.h"
#include "industry_map.h"
#include "landscape.h"
#include "newgrf_cargo.h"
#include "object_map.h"
#include "palette_func.h"
#include "rail.h"
#include "rail_map.h"
#include "road_map.h"
#include "roadveh.h"
#include "settings_type.h"
#include "ship.h"
#include "spritecache.h"
#include "station_map.h"
#include "tile_cmd.h"
#include "town.h"
#include "town_map.h"
#include "train.h"
#include "tree_map.h"
#include "tunnel_map.h"
#include "tunnelbridge_map.h"
#include "vehicle_func.h"
#include "water_map.h"
#include "spriteloader/spriteloader.hpp"

#include "table/sprites.h"

#include "table/airporttile_ids.h"

#include "safeguards.h"

static constexpr float LEVEL = static_cast<float>(TILE_HEIGHT) / TILE_SIZE; ///< Height of a height level.

Colour3D Colour3D::Shaded(float f) const
{
	Colour3D c = *this;
	c.r = static_cast<uint8_t>(std::min(c.r * f, 255.0f));
	c.g = static_cast<uint8_t>(std::min(c.g * f, 255.0f));
	c.b = static_cast<uint8_t>(std::min(c.b * f, 255.0f));
	return c;
}

Colour3D Colour3D::Mix(Colour3D o, float f) const
{
	Colour3D c = *this;
	c.r = static_cast<uint8_t>(r + (o.r - r) * f);
	c.g = static_cast<uint8_t>(g + (o.g - g) * f);
	c.b = static_cast<uint8_t>(b + (o.b - b) * f);
	return c;
}

static constexpr Colour3D CONCRETE{0xCFCBC0};
static constexpr Colour3D STONE{0x9C9488};
static constexpr Colour3D ASPHALT{0x596063};
static constexpr Colour3D PAVEMENT{0xB9B7AE};
static constexpr Colour3D BALLAST{0xA2988A};
static constexpr Colour3D SLEEPER{0x6A4A36};
static constexpr Colour3D STEEL{0xD5DDE0};
static constexpr Colour3D DARK{0x2A363B};
static constexpr Colour3D GLASS{0x86B9CC};
static constexpr Colour3D WATER{0x3E9FC0};
static constexpr Colour3D SNOW{0xF2F6F8};
static constexpr Colour3D DESERT{0xE6CB8A};
static constexpr Colour3D SAND{0xE0CD98};
static constexpr Colour3D DIRT{0xA98D62};

/** Always the same random number for the same input. */
static uint32_t Hash(uint32_t a, uint32_t b = 0, uint32_t c = 0)
{
	uint32_t h = a * 0x9E3779B1u ^ b * 0x85EBCA77u ^ c * 0xC2B2AE3Du;
	h ^= h >> 15;
	h *= 0x2C1B3C6Du;
	h ^= h >> 12;
	h *= 0x297A2D39u;
	return h ^ (h >> 15);
}

/** The same as a number from 0 to 1. */
static float Random01(uint32_t a, uint32_t b = 0, uint32_t c = 0)
{
	return (Hash(a, b, c) & 0xFFFF) / 65535.0f;
}

static Colour3D FromPalette(PixelColour p)
{
	const Colour &c = _cur_palette.palette[p.p];
	return Colour3D{static_cast<uint32_t>(c.r << 16 | c.g << 8 | c.b)};
}

static Colour3D CompanyColour(Colours colour, Shade shade = Shade::Normal)
{
	return IsValidColours(colour) ? FromPalette(GetColourGradient(colour, shade)) : Colour3D{0x8A9499};
}

static Colour3D OwnerColour(Owner owner)
{
	const Company *c = Company::GetIfValid(owner);
	return c == nullptr ? Colour3D{0x8A9499} : CompanyColour(c->colour);
}

/* ---- Simple shapes ---- */

/** Adds shapes to a mesh. */
class Shapes {
public:
	Mesh3D *mesh;
	Vec3 origin{};       ///< Position of (0, 0, 0) of the shapes in the mesh.
	float base = 0;      ///< Height of the ground, relative to the origin of the mesh.
	Material3D material = Material3D::Land;
	float cos = 1, sin = 0; ///< Rotation around the origin.
	float pitch = 0;     ///< Rise per unit of x.

	explicit Shapes(Mesh3D &mesh) : mesh(&mesh) {}

	void Rotate(float angle)
	{
		this->cos = std::cos(angle);
		this->sin = std::sin(angle);
	}

	void Add(const Vec3 &p, const Vec3 &n, Colour3D colour)
	{
		auto pack = [](float f) { return ClampTo<int16_t>(static_cast<int>(std::lround(f * Vertex3D::SCALE))); };
		Vec3 q{p.x * cos - p.y * sin + origin.x, p.x * sin + p.y * cos + origin.y, p.z + p.x * pitch + origin.z};
		mesh->push_back({pack(q.x), pack(q.y), pack(q.z), pack(base),
				static_cast<int8_t>((n.x * cos - n.y * sin) * 127), static_cast<int8_t>((n.x * sin + n.y * cos) * 127), static_cast<int8_t>(n.z * 127),
				material, colour});
	}

	void Quad(const Vec3 &a, const Vec3 &b, const Vec3 &c, const Vec3 &d, Colour3D colour, const Vec3 &n)
	{
		this->Add(a, n, colour);
		this->Add(b, n, colour);
		this->Add(c, n, colour);
		this->Add(d, n, colour);
	}

	/** Quad with the normal to be determined; it is made to point up. */
	void Flat(const Vec3 &a, const Vec3 &b, const Vec3 &c, const Vec3 &d, Colour3D colour)
	{
		Vec3 n = (c - a).Cross(d - b);
		if (n.z < 0) n = n * -1;
		this->Quad(a, b, c, d, colour, n.Normalized());
	}

	/** Triangle facing away from \a inside. */
	void Triangle(const Vec3 &a, const Vec3 &b, const Vec3 &c, Colour3D colour, const Vec3 &inside)
	{
		Vec3 n = (b - a).Cross(c - a).Normalized();
		if (n.Dot(a - inside) < 0) n = n * -1;
		this->Quad(a, b, c, c, colour, n);
	}

	void Box(float x0, float y0, float x1, float y1, float z0, float z1, Colour3D side, Colour3D top)
	{
		this->Quad({x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}, side, {0, -1, 0});
		this->Quad({x0, y1, z0}, {x1, y1, z0}, {x1, y1, z1}, {x0, y1, z1}, side, {0, 1, 0});
		this->Quad({x0, y0, z0}, {x0, y1, z0}, {x0, y1, z1}, {x0, y0, z1}, side, {-1, 0, 0});
		this->Quad({x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1}, {x1, y0, z1}, side, {1, 0, 0});
		this->Quad({x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}, top, {0, 0, 1});
	}

	void Box(float x0, float y0, float x1, float y1, float z0, float z1, Colour3D colour)
	{
		this->Box(x0, y0, x1, y1, z0, z1, colour, colour);
	}

	/** Round thing that may get narrower or wider towards the top; a cone when the upper radius is 0. */
	void Round(float x, float y, float z0, float z1, float r0, float r1, int sides, Colour3D colour, float turn = 0)
	{
		Vec3 last0, last1;
		float slope = (r0 - r1) / std::max(0.001f, z1 - z0);
		for (int i = 0; i <= sides; i++) {
			float a = turn + i * 6.2831853f / sides;
			Vec3 dir{std::cos(a), std::sin(a), 0};
			Vec3 p0 = Vec3{x, y, z0} + dir * r0;
			Vec3 p1 = Vec3{x, y, z1} + dir * r1;
			if (i > 0) {
				float m = a - 3.14159265f / sides;
				Vec3 n = Vec3{std::cos(m), std::sin(m), slope}.Normalized();
				this->Quad(last0, p0, p1, last1, colour, n);
				if (r1 > 0.01f) this->Quad(last1, p1, {x, y, z1}, {x, y, z1}, colour, {0, 0, 1});
			}
			last0 = p0;
			last1 = p1;
		}
	}

	/** Roof with two slanted sides; the ridge is along the longer side. */
	void Gable(float x0, float y0, float x1, float y1, float z, float height, Colour3D roof, Colour3D wall)
	{
		static constexpr float O = 0.03f; ///< How far the roof sticks out.
		Vec3 inside{(x0 + x1) / 2, (y0 + y1) / 2, z};
		if (x1 - x0 >= y1 - y0) {
			float m = inside.y;
			this->Flat({x0 - O, y0 - O, z}, {x1 + O, y0 - O, z}, {x1 + O, m, z + height}, {x0 - O, m, z + height}, roof);
			this->Flat({x0 - O, y1 + O, z}, {x1 + O, y1 + O, z}, {x1 + O, m, z + height}, {x0 - O, m, z + height}, roof);
			this->Triangle({x0, y0, z}, {x0, y1, z}, {x0, m, z + height}, wall, inside);
			this->Triangle({x1, y0, z}, {x1, y1, z}, {x1, m, z + height}, wall, inside);
		} else {
			float m = inside.x;
			this->Flat({x0 - O, y0 - O, z}, {x0 - O, y1 + O, z}, {m, y1 + O, z + height}, {m, y0 - O, z + height}, roof);
			this->Flat({x1 + O, y0 - O, z}, {x1 + O, y1 + O, z}, {m, y1 + O, z + height}, {m, y0 - O, z + height}, roof);
			this->Triangle({x0, y0, z}, {x1, y0, z}, {m, y0, z + height}, wall, inside);
			this->Triangle({x0, y1, z}, {x1, y1, z}, {m, y1, z + height}, wall, inside);
		}
	}
};

/* ---- What the 2D graphics look like ---- */

/** Properties of a sprite that say something about the building it shows. */
struct SpriteLook {
	Colour3D colour{0xB0A89C}; ///< Average colour.
	int height = 0;            ///< Height in normal pixels.
	float company = 0;         ///< Part of it that is in company colours.
	bool valid = false;
};

/** Looks at a sprite instead of preparing it for drawing. */
class SpriteLooker : public SpriteEncoder, public SpriteAllocator {
public:
	SpriteLook look;
	Sprite sprite{};

	bool Is32BppSupported() override { return true; }

	Sprite *Encode(SpriteType, const SpriteLoader::SpriteCollection &collection, SpriteAllocator &) override
	{
		const SpriteLoader::Sprite &s = collection.Root();
		uint64_t r = 0, g = 0, b = 0, n = 0, company = 0;
		size_t size = static_cast<size_t>(s.width) * s.height;
		for (size_t i = 0; i < size; i += 3) {
			const SpriteLoader::CommonPixel &p = s.data[i];
			if (p.a < 128) continue;
			n++;
			if (p.m >= 0xC6 && p.m <= 0xCD) {
				company++;
				continue;
			}
			Colour3D c{static_cast<uint32_t>(p.r << 16 | p.g << 8 | p.b)};
			if (p.m != 0 && c.r + c.g + c.b == 0) c = FromPalette(PixelColour{p.m});
			r += c.r;
			g += c.g;
			b += c.b;
		}
		this->look.height = s.height / ZOOM_BASE;
		if (n > company) {
			uint64_t d = n - company;
			this->look.colour = Colour3D{static_cast<uint32_t>((r / d) << 16 | (g / d) << 8 | (b / d))};
		}
		this->look.company = n == 0 ? 0 : static_cast<float>(company) / n;
		this->look.valid = n > 0;
		return &this->sprite;
	}

protected:
	void *AllocatePtr(size_t) override { return &this->sprite; }
};

static std::unordered_map<SpriteID, SpriteLook> _sprite_looks;

static const SpriteLook &GetSpriteLook(SpriteID image)
{
	image &= SPRITE_MASK;
	auto [it, added] = _sprite_looks.try_emplace(image);
	if (added && SpriteExists(image) && GetSpriteType(image) == SpriteType::Normal) {
		SpriteLooker looker;
		GetRawSprite(image, SpriteType::Normal, &looker, &looker);
		it->second = looker.look;
	}
	return it->second;
}

/* ---- The land ---- */

/** Surface of a tile. The corners are N (0,0), W (1,0), S (1,1) and E (0,1). */
struct Surface {
	float n = 0, w = 0, s = 0, e = 0;
	Corner half = Corner::Invalid; ///< Corner that is raised by a foundation separately.
	float half_z = 0;              ///< Height of that.

	/** Whether the tile is folded from north to south, or else from west to east. */
	bool FoldNS() const { return std::abs(n - s) <= std::abs(w - e); }

	float At(float x, float y) const
	{
		if (this->FoldNS()) {
			if (x >= y) return n + x * (w - n) + y * (s - w);
			return n + y * (e - n) + x * (s - e);
		}
		if (x + y <= 1) return n + x * (w - n) + y * (e - n);
		return s + (1 - x) * (e - s) + (1 - y) * (w - s);
	}

	float Low() const { return std::min({n, w, s, e}); }
	bool IsFlat() const { return n == w && w == s && s == e; }
};

static Surface GetSurface(TileIndex tile, bool foundation = true)
{
	auto [slope, z] = foundation ? GetFoundationSlope(tile) : GetTileSlopeZ(tile);
	Surface result;
	if (IsHalftileSlope(slope)) {
		result.half = GetHalftileSlopeCorner(slope);
		result.half_z = (z + 1) * LEVEL;
		if (IsSteepSlope(slope)) result.half_z += LEVEL;
		slope = RemoveHalftileSlope(slope);
	}
	result.n = (z + GetSlopeZInCorner(slope, Corner::N)) * LEVEL;
	result.w = (z + GetSlopeZInCorner(slope, Corner::W)) * LEVEL;
	result.s = (z + GetSlopeZInCorner(slope, Corner::S)) * LEVEL;
	result.e = (z + GetSlopeZInCorner(slope, Corner::E)) * LEVEL;
	return result;
}

/** Colour of grass; slightly different everywhere. */
static Colour3D GrassColour(uint x, uint y)
{
	static constexpr std::array<Colour3D, 4> grass{Colour3D{0x7DB84E}, Colour3D{0x86AE5C}, Colour3D{0x9DB24B}, Colour3D{0x8FCB52}};
	float large = std::sin(x * 0.13f + 1.7f) * std::cos(y * 0.17f) + 0.5f * std::sin((x + y) * 0.31f);
	return grass[to_underlying(_settings_game.game_creation.landscape)].Shaded(1.0f + 0.05f * large + 0.05f * (Random01(x, y) - 0.5f));
}

static Colour3D SnowOrDesert()
{
	return _settings_game.game_creation.landscape == LandscapeType::Tropic ? DESERT : SNOW;
}

/** Builds the model of a tile. */
class TileBuilder {
public:
	TileBuilder(Mesh3D &mesh, Mesh3D &lines, uint cx, uint cy, bool detailed) :
		shapes(mesh), lines(lines), start_x(cx * CHUNK3D_SIZE), start_y(cy * CHUNK3D_SIZE), detailed(detailed)
	{
		for (uint dy = 0; dy < CHUNK3D_SIZE + 2; dy++) {
			for (uint dx = 0; dx < CHUNK3D_SIZE + 2; dx++) {
				/* Use the nearest tile at the edges of the map. */
				uint tx = Clamp<int>(static_cast<int>(start_x + dx) - 1, 1, Map::MaxX() - 1), ty = Clamp<int>(static_cast<int>(start_y + dy) - 1, 1, Map::MaxY() - 1);
				this->ground_colours[dy * (CHUNK3D_SIZE + 2) + dx] = GroundColour(TileXY(tx, ty));
			}
		}
	}

	void Build(TileIndex tile)
	{
		this->tile = tile;
		this->x = TileX(tile);
		this->y = TileY(tile);
		this->seed = Hash(x, y, 77);
		this->surface = GetSurface(tile);
		this->shapes.origin = this->lines.origin = {static_cast<float>(x - start_x), static_cast<float>(y - start_y), 0};
		this->shapes.base = this->lines.base = this->surface.Low();
		this->shapes.material = Material3D::Land;
		this->lines.material = Material3D::Overlay;

		switch (GetTileType(tile)) {
			case TileType::Clear: this->BuildClear(); break;
			case TileType::Trees: this->BuildTrees(); break;
			case TileType::Railway: this->BuildRail(); break;
			case TileType::Road: this->BuildRoad(); break;
			case TileType::House: this->BuildHouse(); break;
			case TileType::Station: this->BuildStation(); break;
			case TileType::Water: this->BuildWater(); break;
			case TileType::Industry: this->BuildIndustry(); break;
			case TileType::TunnelBridge: this->BuildTunnelBridge(); break;
			case TileType::Object: this->BuildObject(); break;
			default: return;
		}
		this->BuildFoundation();
		if (IsBridgeAbove(tile)) this->BuildBridgeMiddle();
	}

private:
	Shapes shapes;
	Shapes lines;
	uint start_x, start_y;
	bool detailed;

	TileIndex tile{};
	uint x = 0, y = 0;
	uint32_t seed = 0;
	Surface surface;

	/** Colours of the ground of this piece of the map and the tiles around it. */
	std::array<Colour3D, (CHUNK3D_SIZE + 2) * (CHUNK3D_SIZE + 2)> ground_colours;

	/** Colour of the ground at a corner of a tile: that of the tiles around it. */
	Colour3D CornerColour(uint dx, uint dy) const
	{
		uint cx = this->x - this->start_x + dx, cy = this->y - this->start_y + dy;
		uint r = 0, g = 0, b = 0;
		for (uint i = 0; i < 4; i++) {
			const Colour3D &c = this->ground_colours[(cy + i / 2) * (CHUNK3D_SIZE + 2) + cx + i % 2];
			r += c.r;
			g += c.g;
			b += c.b;
		}
		return Colour3D{(r / 4) << 16 | (g / 4) << 8 | (b / 4)};
	}

	/** Direction of the land at a corner of a tile. */
	Vec3 CornerNormal(uint dx, uint dy) const
	{
		int cx = this->x + dx, cy = this->y + dy;
		auto height = [](int x, int y) { return TileHeight(TileXY(Clamp<int>(x, 0, Map::MaxX()), Clamp<int>(y, 0, Map::MaxY()))) * LEVEL; };
		return Vec3{(height(cx - 1, cy) - height(cx + 1, cy)) / 2, (height(cx, cy - 1) - height(cx, cy + 1)) / 2, 1}.Normalized();
	}

	/** Natural ground, that has no visible borders between tiles. */
	void Ground()
	{
		const Surface &s = this->surface;
		const std::array<Vec3, 4> p{Vec3{0, 0, s.n}, Vec3{1, 0, s.w}, Vec3{1, 1, s.s}, Vec3{0, 1, s.e}};
		std::array<Colour3D, 4> colours;
		std::array<Vec3, 4> normals;
		for (int i = 0; i < 4; i++) {
			uint dx = i == 1 || i == 2, dy = i >= 2;
			colours[i] = this->CornerColour(dx, dy);
			normals[i] = this->CornerNormal(dx, dy);
		}
		auto triangle = [&](int a, int b, int c) {
			Vec3 n = (p[b] - p[a]).Cross(p[c] - p[a]).Normalized();
			for (int i : {a, b, c, c}) this->shapes.Add(p[i], (n + normals[i] * 1.5f).Normalized(), colours[i]);
		};
		if (s.FoldNS()) {
			triangle(0, 1, 2);
			triangle(0, 2, 3);
		} else {
			triangle(0, 1, 3);
			triangle(1, 2, 3);
		}
	}

	void Ground(Colour3D colour)
	{
		const Surface &s = this->surface;
		Vec3 n{0, 0, s.n}, w{1, 0, s.w}, c{1, 1, s.s}, e{0, 1, s.e};
		if (s.IsFlat()) {
			this->shapes.Flat(n, w, c, e, colour);
		} else if (s.FoldNS()) {
			this->shapes.Flat(n, w, c, c, colour);
			this->shapes.Flat(n, c, e, e, colour);
		} else {
			this->shapes.Flat(n, w, e, e, colour);
			this->shapes.Flat(w, c, e, e, colour);
		}
	}

	/** Walls below what was made level to build on. */
	void BuildFoundation()
	{
		this->shapes.material = Material3D::Land;
		const Surface &s = this->surface;
		auto wall = [&](Vec3 a, Vec3 b, float za, float zb, Vec3 normal) {
			if (a.z <= za + 0.01f && b.z <= zb + 0.01f) return;
			this->shapes.Quad({a.x, a.y, std::min(a.z, za)}, {b.x, b.y, std::min(b.z, zb)}, b, a, STONE, normal);
		};
		auto neighbour = [&](int dx, int dy) {
			if (this->x + dx > Map::MaxX() || this->y + dy > Map::MaxY()) return Surface{};
			TileIndex t = TileXY(this->x + dx, this->y + dy);
			return IsTileType(t, TileType::Void) ? GetSurface(t, false) : GetSurface(t);
		};
		if (x > 0) { Surface o = neighbour(-1, 0); wall({0, 0, s.n}, {0, 1, s.e}, o.w, o.s, {-1, 0, 0}); }
		if (y > 0) { Surface o = neighbour(0, -1); wall({0, 0, s.n}, {1, 0, s.w}, o.e, o.s, {0, -1, 0}); }
		{ Surface o = neighbour(1, 0); wall({1, 0, s.w}, {1, 1, s.s}, o.n, o.e, {1, 0, 0}); }
		{ Surface o = neighbour(0, 1); wall({0, 1, s.e}, {1, 1, s.s}, o.n, o.w, {0, 1, 0}); }

		if (s.half != Corner::Invalid) {
			/* The raised corner with the two next to it, in the order W, S, E, N. */
			static constexpr float corners[4][3][2] = {{{0, 0}, {1, 0}, {1, 1}}, {{1, 0}, {1, 1}, {0, 1}}, {{1, 1}, {0, 1}, {0, 0}}, {{0, 1}, {0, 0}, {1, 0}}};
			auto p = [&](int i, bool top) {
				const auto &corner = corners[to_underlying(s.half)][i];
				float px = corner[0], py = corner[1];
				return Vec3{px, py, top ? s.half_z : std::min(s.half_z, s.At(px, py))};
			};
			this->shapes.Flat(p(0, true), p(1, true), p(2, true), p(2, true), GroundColour(tile));
			for (int i = 0; i < 3; i++) {
				int j = (i + 1) % 3;
				Vec3 d = p(j, true) - p(i, true);
				Vec3 n = Vec3{d.y, -d.x, 0}.Normalized();
				if (n.Dot(p((i + 2) % 3, true) - p(i, true)) > 0) n = n * -1;
				this->shapes.Quad(p(i, false), p(j, false), p(j, true), p(i, true), STONE, n);
			}
		}
	}

	/** Whether there are trees on a tile that make a wood together with others. */
	static bool IsWooded(int tx, int ty)
	{
		if (tx < 1 || ty < 1 || tx >= static_cast<int>(Map::MaxX()) || ty >= static_cast<int>(Map::MaxY())) return false;
		TileIndex t = TileXY(tx, ty);
		return IsTileType(t, TileType::Trees) && GetTreeType(t) != TREE_CACTUS && GetTreeGrowth(t) < TreeGrowthStage::Dying2;
	}

	/** How much a tile is inside a wood, from 0 for a lonely tree to 1 when there are trees all around. */
	static float WoodDensity(TileIndex tile)
	{
		int tx = TileX(tile), ty = TileY(tile), n = 0;
		if (!IsWooded(tx, ty)) return 0;
		for (int dy = -1; dy <= 1; dy++) {
			for (int dx = -1; dx <= 1; dx++) n += (dx != 0 || dy != 0) && IsWooded(tx + dx, ty + dy);
		}
		return Clamp((n - 1) / 5.0f, 0.0f, 1.0f);
	}

	/** Colour of the ground below whatever is on the tile. */
	static Colour3D GroundColour(TileIndex tile)
	{
		Colour3D grass = GrassColour(TileX(tile), TileY(tile));
		switch (GetTileType(tile)) {
			case TileType::Clear:
				if (IsSnowTile(tile)) return grass.Mix(SNOW, 0.25f + 0.25f * GetClearDensity(tile));
				switch (GetClearGround(tile)) {
					case ClearGround::Grass: return DIRT.Mix(grass, 0.4f + 0.2f * GetClearDensity(tile));
					case ClearGround::Rough: return grass.Shaded(0.9f);
					case ClearGround::Rocks: return grass.Mix(Colour3D{0x9A968C}, 0.35f);
					case ClearGround::Desert: return grass.Mix(DESERT, GetClearDensity(tile) >= 3 ? 1.0f : 0.5f);
					default: return grass;
				}

			case TileType::Trees:
				switch (GetTreeGround(tile)) {
					case TreeGround::SnowOrDesert:
					case TreeGround::RoughSnow: return grass.Mix(SnowOrDesert(), 0.25f + 0.25f * GetTreeDensity(tile));
					case TreeGround::Shore: return SAND;
					default: return grass.Shaded(0.94f).Mix(Colour3D{0x47602F}, 0.85f * WoodDensity(tile));
				}

			case TileType::Railway:
				if (IsSnowOrDesertRailGround(tile)) return SnowOrDesert();
				return GetRailGroundType(tile) == RailGroundType::Barren ? DIRT : grass;

			case TileType::Road:
				if (IsOnSnowOrDesert(tile)) return SnowOrDesert();
				if (IsRoadDepot(tile) || GetRoadside(tile) == Roadside::Barren) return DIRT.Mix(grass, 0.3f);
				return grass;

			case TileType::TunnelBridge:
				return HasTunnelBridgeSnowOrDesert(tile) ? SnowOrDesert() : grass;

			case TileType::Water:
				return SAND;

			case TileType::House:
				return IsSnowAt(tile) ? SNOW : grass.Mix(PAVEMENT, 0.2f);

			default: return grass;
		}
	}

	/** Whether there is snow at this height. */
	static bool IsSnowAt(TileIndex tile)
	{
		return _settings_game.game_creation.landscape == LandscapeType::Arctic && GetTileZ(tile) >= GetSnowLine();
	}

	/** Surface that follows the ground, slightly above it. */
	void Patch(float x0, float y0, float x1, float y1, float dz, Colour3D colour, const Surface &s)
	{
		this->shapes.Flat({x0, y0, s.At(x0, y0) + dz}, {x1, y0, s.At(x1, y0) + dz}, {x1, y1, s.At(x1, y1) + dz}, {x0, y1, s.At(x0, y1) + dz}, colour);
	}

	void BuildClear()
	{
		if (!IsSnowTile(tile) && GetClearGround(tile) == ClearGround::Fields) {
			static constexpr std::array<Colour3D, 9> crops{0xE2C35B, 0xC9A64A, 0x9FBF4C, 0xB88B52, 0xD8B24E, 0x8FAE46, 0xE9D27A, 0xA67B4B, 0xBFC45A};
			Colour3D crop = crops[GetFieldType(tile) % crops.size()].Shaded(0.97f + 0.06f * Random01(x, y));
			this->Ground(crop);
			if (this->detailed) {
				for (float a = 0.08f; a < 0.95f; a += 0.25f) this->Patch(0, a, 1, a + 0.11f, 0.012f, crop.Shaded(0.88f), this->surface);
				if (GetFence(tile, DiagDirection::SW) != 0) this->Hedge(0.97f, 0, 1, 1);
				if (GetFence(tile, DiagDirection::SE) != 0) this->Hedge(0, 0.97f, 1, 1);
			}
			return;
		}

		this->Ground();
		if (!this->detailed) return;
		ClearGround ground = GetClearGround(tile);
		if (ground == ClearGround::Rocks) {
			for (int i = 0; i < 4; i++) {
				float px = 0.15f + 0.7f * Random01(seed, i), py = 0.15f + 0.7f * Random01(seed, i, 1), r = 0.07f + 0.1f * Random01(seed, i, 2);
				this->shapes.Round(px, py, surface.At(px, py) - 0.02f, surface.At(px, py) + r, r, r * 0.45f, 5, Colour3D{0x96928A}.Shaded(0.9f + 0.2f * Random01(seed, i, 3)), i);
			}
		} else if (ground == ClearGround::Rough && !IsSnowTile(tile)) {
			for (int i = 0; i < 3; i++) {
				float px = 0.1f + 0.8f * Random01(seed, i), py = 0.1f + 0.8f * Random01(seed, i, 1);
				this->shapes.Round(px, py, surface.At(px, py), surface.At(px, py) + 0.07f, 0.06f, 0, 4, GrassColour(x, y).Shaded(0.75f));
			}
		}
	}

	void Hedge(float x0, float y0, float x1, float y1)
	{
		Colour3D c{0x5E8F43};
		float a = surface.At(x0, y0), b = surface.At(x1, y1);
		bool along_x = x1 - x0 > y1 - y0;
		Vec3 n = along_x ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
		this->shapes.Quad({x0, y0, a}, {along_x ? x1 : x0, along_x ? y0 : y1, b}, {along_x ? x1 : x0, along_x ? y0 : y1, b + 0.07f}, {x0, y0, a + 0.07f}, c, n);
		this->shapes.Flat({x0, y0, a + 0.07f}, {x1, along_x ? y0 : y0, along_x ? b + 0.07f : a + 0.07f}, {x1, y1, b + 0.07f}, {x0, y1, along_x ? a + 0.07f : b + 0.07f}, c);
	}

	void Conifer(float px, float py, float z, float size, Colour3D c)
	{
		if (!this->detailed) {
			this->shapes.Round(px, py, z, z + 0.85f * size, 0.2f * size, 0, 4, c, px);
			return;
		}
		this->shapes.Round(px, py, z, z + 0.16f * size, 0.035f * size, 0.03f * size, 4, {0x7A5538});
		this->shapes.Round(px, py, z + 0.14f * size, z + 0.62f * size, 0.21f * size, 0, 6, c, px);
		this->shapes.Round(px, py, z + 0.42f * size, z + 0.9f * size, 0.15f * size, 0, 6, c.Shaded(1.14f), py);
	}

	void Broadleaf(float px, float py, float z, float size, Colour3D c)
	{
		if (!this->detailed) {
			this->shapes.Round(px, py, z + 0.1f * size, z + 0.65f * size, 0.21f * size, 0.08f * size, 4, c, px);
			return;
		}
		this->shapes.Round(px, py, z, z + 0.26f * size, 0.035f * size, 0.03f * size, 4, {0x7A5538});
		this->shapes.Round(px, py, z + 0.18f * size, z + 0.36f * size, 0.13f * size, 0.25f * size, 7, c.Shaded(0.84f), px);
		this->shapes.Round(px, py, z + 0.36f * size, z + 0.58f * size, 0.25f * size, 0.2f * size, 7, c, px);
		this->shapes.Round(px, py, z + 0.58f * size, z + 0.76f * size, 0.2f * size, 0.05f * size, 7, c.Shaded(1.12f), px);
	}

	void BuildTrees()
	{
		if (GetTreeGround(tile) == TreeGround::Shore) {
			this->BuildShore();
		} else {
			this->Ground();
		}
		this->shapes.material = Material3D::Plant;

		static constexpr std::array<Point, 8> places{{{24, 26}, {72, 70}, {74, 24}, {27, 74}, {50, 48}, {50, 10}, {10, 50}, {92, 48}}};
		TreeType type = GetTreeType(tile);
		TreeGrowthStage growth = GetTreeGrowth(tile);
		uint count = GetTreeCount(tile);
		float wood = WoodDensity(tile);
		/* The game has at most four trees on a tile; that is not enough for a wood. */
		uint shown = count;
		if (wood > 0 && count > 1) shown += static_cast<uint>(wood * (this->detailed ? 4 : 2) + 0.5f);
		/* Trees may hang over the edge of the tile when there are trees next to it, but not over a track or road. */
		float min_x = IsWooded(x - 1, y) ? 0.04f : 0.24f, max_x = IsWooded(x + 1, y) ? 0.96f : 0.76f;
		float min_y = IsWooded(x, y - 1) ? 0.04f : 0.24f, max_y = IsWooded(x, y + 1) ? 0.96f : 0.76f;
		/* Parts of a wood are lighter or darker. */
		float stand = 1.0f + 0.1f * std::sin(x * 0.37f + 0.8f * std::sin(y * 0.23f)) * std::cos(y * 0.41f);
		for (uint i = 0; i < shown; i++) {
			float px = Clamp(places[i].x / 100.0f + 0.24f * (Random01(seed, i) - 0.5f), min_x, max_x);
			float py = Clamp(places[i].y / 100.0f + 0.24f * (Random01(seed, i, 1) - 0.5f), min_y, max_y);
			float z = surface.At(px, py);
			float size = (0.75f + 0.45f * Random01(seed, i, 2)) * (1.0f + 0.4f * wood);
			if (i + 1 == count && growth < TreeGrowthStage::Grown) size *= 0.4f + 0.2f * to_underlying(growth);
			if (i >= count) size *= 0.8f;
			float tint = stand * (0.9f + 0.2f * Random01(seed, i, 3));
			if (growth >= TreeGrowthStage::Dying2) {
				this->shapes.Round(px, py, z, z + 0.4f * size, 0.04f, 0.01f, 4, {0x8A7258});
				continue;
			}
			if (type >= TREE_TOYLAND) {
				static constexpr std::array<Colour3D, 4> sweets{0xF07C9A, 0xF5C542, 0x6CC6C0, 0xB58AE0};
				this->shapes.Round(px, py, z, z + 0.45f * size, 0.03f, 0.03f, 4, {0xFFFFFF});
				this->shapes.Round(px, py, z + 0.4f * size, z + 0.75f * size, 0.2f * size, 0.12f * size, 6, sweets[(type + i) % 4]);
			} else if (type == TREE_CACTUS) {
				this->shapes.Round(px, py, z, z + 0.45f * size, 0.05f, 0.045f, 5, {0x5E9A56});
				this->shapes.Box(px - 0.12f, py - 0.02f, px + 0.12f, py + 0.02f, z + 0.2f, z + 0.25f, {0x5E9A56});
			} else if (type >= TREE_SUB_TROPICAL || (type >= TREE_RAINFOREST && type % 3 == 0)) {
				Colour3D c = Colour3D{0x4FA04A}.Shaded(tint);
				this->shapes.Round(px, py, z, z + 0.6f * size, 0.035f, 0.025f, 4, {0x9A7A50});
				this->shapes.Round(px, py, z + 0.5f * size, z + 0.64f * size, 0.3f * size, 0, 5, c, px * 7);
			} else if (type >= TREE_RAINFOREST) {
				this->Broadleaf(px, py, z, size * 1.2f, Colour3D{0x3D8F45}.Shaded(tint));
			} else if (type >= TREE_SUB_ARCTIC) {
				Colour3D c = Colour3D{0x3A7F55}.Shaded(tint);
				if (GetTreeGround(tile) == TreeGround::SnowOrDesert || GetTreeGround(tile) == TreeGround::RoughSnow) c = c.Mix(SNOW, 0.35f);
				this->Conifer(px, py, z, size * 1.1f, c);
			} else if (type % 3 == 0) {
				this->Conifer(px, py, z, size * 1.1f, Colour3D{0x3E8A4C}.Shaded(tint));
			} else {
				static constexpr std::array<Colour3D, 4> leaves{0x55994A, 0x6BA545, 0x478C48, 0x7FAE4A};
				Colour3D c = leaves[Hash(type, 3) % 4];
				/* A few have the colours of autumn. */
				if (Random01(seed, i, 4) < 0.06f) c = {0xC98B3C};
				this->Broadleaf(px, py, z, size, c.Shaded(tint));
			}
		}

		/* Bushes at the edge of a wood. */
		if (!this->detailed || wood <= 0.1f || wood >= 0.95f || type >= TREE_TOYLAND) return;
		for (uint i = 0; i < 3; i++) {
			float px = 0.15f + 0.7f * Random01(seed, i, 5), py = 0.15f + 0.7f * Random01(seed, i, 6);
			float z = surface.At(px, py), size = 0.07f + 0.06f * Random01(seed, i, 7);
			this->shapes.Round(px, py, z, z + size * 1.3f, size, size * 0.4f, 6, Colour3D{0x4F8A3E}.Shaded(0.9f + 0.25f * Random01(seed, i, 8)), px);
		}
	}

	/* -- Water -- */

	void Sea(float z)
	{
		/* High enough to cover the edge of the beach. */
		z += 0.04f;
		this->shapes.material = Material3D::Water;
		this->shapes.Flat({0, 0, z}, {1, 0, z}, {1, 1, z}, {0, 1, z}, WATER);
		this->shapes.material = Material3D::Land;
	}

	void BuildShore()
	{
		this->Ground();
		if (surface.Low() < 0.01f) this->Sea(0);
	}

	void BuildWater()
	{
		switch (GetWaterTileType(tile)) {
			case WaterTileType::Coast:
			case WaterTileType::CoastRocks:
				this->BuildShore();
				break;

			case WaterTileType::Lock: {
				this->Ground(CONCRETE);
				this->shapes.material = Material3D::Water;
				Axis axis = DiagDirToAxis(GetLockDirection(tile));
				float a = 0.18f, b = 0.82f;
				if (axis == Axis::X) this->Patch(0, a, 1, b, 0.02f, WATER, surface); else this->Patch(a, 0, b, 1, 0.02f, WATER, surface);
				this->shapes.material = Material3D::Land;
				break;
			}

			case WaterTileType::Depot:
				this->Sea(surface.Low());
				this->BuildCaptured(OwnerColour(GetTileOwner(tile)), 0.5f);
				break;

			default:
				if (!surface.IsFlat()) {
					/* River going down. */
					this->shapes.material = Material3D::Water;
					this->Ground(WATER.Mix({0xFFFFFF}, 0.35f));
					this->shapes.material = Material3D::Land;
					break;
				}
				this->Sea(surface.n);
				if (IsCanal(tile)) this->BuildCanalEdges();
				break;
		}
	}

	void BuildCanalEdges()
	{
		static constexpr std::array<std::array<float, 4>, 4> edges{{{0, 0, 0.08f, 1}, {0, 0.92f, 1, 1}, {0.92f, 0, 1, 1}, {0, 0, 1, 0.08f}}};
		for (DiagDirection d = DiagDirection::Begin; d < DiagDirection::End; d++) {
			TileIndex t = TileAddByDiagDir(tile, d);
			if (IsValidTile(t) && (IsTileType(t, TileType::Water) || (IsTileType(t, TileType::Station) && IsTileOnWater(t)))) continue;
			auto &e = edges[to_underlying(d)];
			this->shapes.Box(e[0], e[1], e[2], e[3], surface.n - 0.02f, surface.n + 0.05f, CONCRETE);
		}
	}

	/* -- Tracks -- */

	/** Ends of a piece of track. */
	static std::pair<Vec3, Vec3> TrackEnds(Track track)
	{
		switch (track) {
			case Track::X: return {{0, 0.5f, 0}, {1, 0.5f, 0}};
			case Track::Y: return {{0.5f, 0, 0}, {0.5f, 1, 0}};
			case Track::Upper: return {{0, 0.5f, 0}, {0.5f, 0, 0}};
			case Track::Lower: return {{1, 0.5f, 0}, {0.5f, 1, 0}};
			case Track::Left: return {{0.5f, 0, 0}, {1, 0.5f, 0}};
			default: return {{0, 0.5f, 0}, {0.5f, 1, 0}};
		}
	}

	/** Strip along a line from \a a to \a b, sideways from \a from to \a to. */
	static void Strip(Shapes &out, const Vec3 &a, const Vec3 &b, float from, float to, float dz, Colour3D colour, float extend = 0)
	{
		Vec3 d = b - a;
		float l = std::sqrt(d.x * d.x + d.y * d.y);
		Vec3 along{d.x / l, d.y / l, d.z / l}, side{-d.y / l, d.x / l, 0}, up{0, 0, dz};
		Vec3 p = a - along * extend, q = b + along * extend;
		out.Flat(p + side * from + up, q + side * from + up, q + side * to + up, p + side * to + up, colour);
	}

	void TrackLine(Vec3 a, Vec3 b, RailType railtype, bool ballast = true)
	{
		Vec3 d = b - a;
		float l = std::sqrt(d.x * d.x + d.y * d.y);
		this->shapes.material = Material3D::Land;
		if (ballast) Strip(this->shapes, a, b, -0.21f, 0.21f, 0.018f, BALLAST, 0.05f);
		if (railtype == RAILTYPE_MONO || railtype == RAILTYPE_MAGLEV) {
			this->shapes.material = Material3D::Track;
			Strip(this->shapes, a, b, -0.08f, 0.08f, 0.055f, railtype == RAILTYPE_MONO ? CONCRETE : Colour3D{0x8C9AA5}, 0.02f);
		} else {
			if (this->detailed) {
				Vec3 side{-d.y / l, d.x / l, 0};
				int n = static_cast<int>(std::lround(l * 7));
				for (int i = 0; i < n; i++) {
					Vec3 c = a + d * ((i + 0.5f) / n);
					Strip(this->shapes, c - side * 0.15f, c + side * 0.15f, -0.026f, 0.026f, 0.028f, SLEEPER);
				}
			}
			this->shapes.material = Material3D::Track;
			Strip(this->shapes, a, b, -0.095f, -0.07f, 0.045f, STEEL, 0.02f);
			Strip(this->shapes, a, b, 0.07f, 0.095f, 0.045f, STEEL, 0.02f);
		}
		this->shapes.material = Material3D::Land;
		if (railtype == RAILTYPE_ELECTRIC && this->detailed) {
			Vec3 up{0, 0, 0.4f};
			Strip(this->shapes, a, b, -0.006f, 0.006f, 0.4f, DARK);
			if (l > 0.9f && (x + y) % 2 == 0) {
				Vec3 m = (a + b) * 0.5f, side = Vec3{-d.y / l, d.x / l, 0} * 0.27f;
				Vec3 foot = m + side;
				this->shapes.Box(foot.x - 0.014f, foot.y - 0.014f, foot.x + 0.014f, foot.y + 0.014f, foot.z, foot.z + 0.45f, {0x77858C});
				Strip(this->shapes, m + up, foot + up, -0.012f, 0.012f, 0.02f, {0x77858C});
			}
		}
		Strip(this->lines, a, b, -0.2f, 0.2f, 0.06f, Colour3D{0x0A78D6}, 0.08f);
	}

	void BuildTrack(Track track, RailType railtype)
	{
		auto [a, b] = TrackEnds(track);
		static constexpr CornerIndexArray<Track> tracks{Track::Left, Track::Lower, Track::Right, Track::Upper};
		if (surface.half != Corner::Invalid && tracks[surface.half] == track) {
			a.z = b.z = surface.half_z;
		} else {
			a.z = surface.At(a.x, a.y);
			b.z = surface.At(b.x, b.y);
		}
		this->TrackLine(a, b, railtype);
	}

	void BuildSignals()
	{
		for (Track track = Track::Begin; track < Track::End; track = static_cast<Track>(to_underlying(track) + 1)) {
			if (!HasTrack(tile, track) || !HasSignalOnTrack(tile, track)) continue;
			auto [a, b] = TrackEnds(track);
			for (Trackdir td : {TrackToTrackdir(track), ReverseTrackdir(TrackToTrackdir(track))}) {
				if (!HasSignalOnTrackdir(tile, td)) continue;
				/* Trackdirs along the first half of the tracks go to the south or east. */
				DiagDirection exit = TrackdirToExitdir(td);
				static constexpr DiagDirectionIndexArray<Point> exits{Point{0, 50}, Point{50, 100}, Point{100, 50}, Point{50, 0}};
				Vec3 to{exits[exit].x / 100.0f, exits[exit].y / 100.0f, 0};
				Vec3 from = std::abs(to.x - a.x) + std::abs(to.y - a.y) < 0.01f ? b : a;
				Vec3 d = (to - from).Normalized();
				bool left = _settings_game.construction.train_signal_side == TrainSignalSide::Left ||
						(_settings_game.construction.train_signal_side == TrainSignalSide::RoadVehicleDrivingSide && _settings_game.vehicle.road_side == RoadVehicleDrivingSide::Left);
				Vec3 side = Vec3{-d.y, d.x, 0} * (left ? 0.25f : -0.25f);
				Vec3 p = from + (to - from) * 0.5f + side;
				float z = surface.At(Clamp(p.x, 0.0f, 1.0f), Clamp(p.y, 0.0f, 1.0f));
				this->shapes.material = Material3D::Track;
				this->shapes.Box(p.x - 0.015f, p.y - 0.015f, p.x + 0.015f, p.y + 0.015f, z, z + 0.36f, {0x59656A});
				this->shapes.Box(p.x - 0.045f, p.y - 0.045f, p.x + 0.045f, p.y + 0.045f, z + 0.34f, z + 0.52f, DARK);
				bool green = GetSignalStateByTrackdir(tile, td) == SignalState::Green;
				Vec3 l = p - d * 0.05f;
				this->shapes.material = Material3D::Light;
				float lz = z + (green ? 0.36f : 0.43f);
				this->shapes.Box(l.x - 0.03f, l.y - 0.03f, l.x + 0.03f, l.y + 0.03f, lz, lz + 0.065f, green ? Colour3D{0x3DDC6A} : Colour3D{0xFF4A36});
				this->shapes.material = Material3D::Land;
			}
		}
	}

	/** Shed with a door. */
	void BuildShed(DiagDirection dir, Colour3D colour)
	{
		static constexpr float A = 0.12f, B = 0.88f, H = 0.42f;
		float z = surface.Low();
		this->shapes.material = Material3D::Building;
		float x0 = A, y0 = A, x1 = B, y1 = B;
		switch (dir) {
			case DiagDirection::NE: x0 = 0.2f; x1 = 0.97f; break;
			case DiagDirection::SW: x0 = 0.03f; x1 = 0.8f; break;
			case DiagDirection::NW: y0 = 0.2f; y1 = 0.97f; break;
			default: y0 = 0.03f; y1 = 0.8f; break;
		}
		this->shapes.Box(x0, y0, x1, y1, z, z + H, {0xE8DCC6});
		/* The ridge follows the direction of the track. */
		if (DiagDirToAxis(dir) == Axis::X) {
			this->shapes.Gable(x0 - 0.02f, y0 + 0.001f, x1 + 0.06f, y1, z + H, 0.2f, colour, {0xE8DCC6});
		} else {
			this->shapes.Gable(x0 + 0.001f, y0 - 0.02f, x1, y1 + 0.06f, z + H, 0.2f, colour, {0xE8DCC6});
		}
		float d = 0.012f;
		switch (dir) {
			case DiagDirection::NE: this->shapes.Quad({x0 - d, 0.3f, z}, {x0 - d, 0.7f, z}, {x0 - d, 0.7f, z + 0.36f}, {x0 - d, 0.3f, z + 0.36f}, DARK, {-1, 0, 0}); break;
			case DiagDirection::SW: this->shapes.Quad({x1 + d, 0.3f, z}, {x1 + d, 0.7f, z}, {x1 + d, 0.7f, z + 0.36f}, {x1 + d, 0.3f, z + 0.36f}, DARK, {1, 0, 0}); break;
			case DiagDirection::NW: this->shapes.Quad({0.3f, y0 - d, z}, {0.7f, y0 - d, z}, {0.7f, y0 - d, z + 0.36f}, {0.3f, y0 - d, z + 0.36f}, DARK, {0, -1, 0}); break;
			default: this->shapes.Quad({0.3f, y1 + d, z}, {0.7f, y1 + d, z}, {0.7f, y1 + d, z + 0.36f}, {0.3f, y1 + d, z + 0.36f}, DARK, {0, 1, 0}); break;
		}
		this->shapes.material = Material3D::Land;
	}

	void BuildRail()
	{
		this->Ground();
		if (IsRailDepot(tile)) {
			this->BuildTrack(GetRailDepotTrack(tile), GetRailType(tile));
			this->BuildShed(GetRailDepotDirection(tile), OwnerColour(GetTileOwner(tile)));
			return;
		}
		for (Track track : GetTrackBits(tile)) this->BuildTrack(track, GetRailType(tile));
		if (HasSignals(tile)) this->BuildSignals();
	}

	/* -- Roads -- */

	void RoadPieces(RoadBits bits, bool paved, bool tram, const Surface &s)
	{
		static constexpr float W = 0.27f, P = 0.42f;
		auto pieces = [&](float w, float dz, Colour3D c) {
			this->Patch(0.5f - w, 0.5f - w, 0.5f + w, 0.5f + w, dz, c, s);
			if (bits.Test(RoadBit::NE)) this->Patch(0, 0.5f - w, 0.5f - w, 0.5f + w, dz, c, s);
			if (bits.Test(RoadBit::SW)) this->Patch(0.5f + w, 0.5f - w, 1, 0.5f + w, dz, c, s);
			if (bits.Test(RoadBit::NW)) this->Patch(0.5f - w, 0, 0.5f + w, 0.5f - w, dz, c, s);
			if (bits.Test(RoadBit::SE)) this->Patch(0.5f - w, 0.5f + w, 0.5f + w, 1, dz, c, s);
		};
		if (paved) pieces(P, 0.012f, PAVEMENT);
		pieces(W, 0.022f, ASPHALT);
		if (this->detailed && !tram && (bits == ROAD_X || bits == ROAD_Y)) {
			for (float a = 0.1f; a < 0.95f; a += 0.33f) {
				if (bits == ROAD_X) this->Patch(a, 0.49f, a + 0.16f, 0.51f, 0.03f, {0xE8E6DA}, s); else this->Patch(0.49f, a, 0.51f, a + 0.16f, 0.03f, {0xE8E6DA}, s);
			}
		}
		if (tram) {
			auto rail = [&](Vec3 a, Vec3 b) {
				a.z = s.At(a.x, a.y);
				b.z = s.At(b.x, b.y);
				for (float o : {-0.17f, -0.09f, 0.09f, 0.17f}) Strip(this->shapes, a, b, o - 0.009f, o + 0.009f, 0.032f, STEEL);
			};
			Vec3 m{0.5f, 0.5f, 0};
			if (bits.Test(RoadBit::NE)) rail({0, 0.5f, 0}, m);
			if (bits.Test(RoadBit::SW)) rail(m, {1, 0.5f, 0});
			if (bits.Test(RoadBit::NW)) rail({0.5f, 0, 0}, m);
			if (bits.Test(RoadBit::SE)) rail(m, {0.5f, 1, 0});
		}
	}

	void BuildRoad()
	{
		this->Ground();
		if (IsRoadDepot(tile)) {
			DiagDirection dir = GetRoadDepotDirection(tile);
			this->RoadPieces(DiagDirToRoadBits(dir), false, false, surface);
			this->BuildShed(dir, OwnerColour(GetTileOwner(tile)));
			return;
		}
		if (IsLevelCrossing(tile)) {
			this->RoadPieces(GetCrossingRoadBits(tile), false, HasRoadTypeTram(tile), surface);
			auto [a, b] = TrackEnds(GetCrossingRailTrack(tile));
			a.z = surface.At(a.x, a.y) + 0.012f;
			b.z = surface.At(b.x, b.y) + 0.012f;
			this->TrackLine(a, b, GetRailType(tile), false);
			this->shapes.material = Material3D::Light;
			Colour3D light = IsCrossingBarred(tile) ? Colour3D{0xFF4A36} : Colour3D{0xF4F1E6};
			for (float c : {0.16f, 0.84f}) this->shapes.Box(c - 0.03f, c - 0.03f, c + 0.03f, c + 0.03f, surface.At(c, c), surface.At(c, c) + 0.22f, light);
			return;
		}

		RoadBits bits = GetAllRoadBits(tile);
		Roadside side = GetRoadside(tile);
		bool paved = side == Roadside::Paved || side == Roadside::StreetLights || side == Roadside::Trees || side == Roadside::PavedRoadWorks;
		this->RoadPieces(bits, paved, HasRoadTypeTram(tile), surface);
		if (!this->detailed || !surface.IsFlat()) return;
		if (side == Roadside::Trees) {
			this->shapes.material = Material3D::Plant;
			for (float c : {0.1f, 0.9f}) this->Broadleaf(c, 1 - c, surface.n, 0.55f, {0x5AA34A});
		} else if (side == Roadside::StreetLights) {
			for (float c : {0.13f, 0.87f}) {
				this->shapes.Box(c - 0.01f, 1 - c - 0.01f, c + 0.01f, 1 - c + 0.01f, surface.n, surface.n + 0.36f, {0x59656A});
				this->shapes.material = Material3D::Light;
				this->shapes.Box(c - 0.03f, 1 - c - 0.03f, c + 0.03f, 1 - c + 0.03f, surface.n + 0.35f, surface.n + 0.38f, {0xFFF0C0});
				this->shapes.material = Material3D::Land;
			}
		}
	}

	/* -- Buildings -- */

	/** Let the game tell what it would draw here. */
	std::vector<CapturedSprite> Capture()
	{
		std::vector<CapturedSprite> result;
		TileInfo ti;
		ti.x = this->x * TILE_SIZE;
		ti.y = this->y * TILE_SIZE;
		ti.tile = this->tile;
		std::tie(ti.tileh, ti.z) = GetTilePixelSlope(this->tile);
		_sprite_capture = &result;
		_tile_type_procs[GetTileType(this->tile)]->draw_tile_proc(&ti);
		_sprite_capture = nullptr;
		return result;
	}

	/** Shape of what was captured, in tiles; empty when it is just something flat. */
	struct Body {
		float x0, y0, x1, y1, z, height;
		Colour3D colour;
	};

	Body GetBody(const CapturedSprite &c, Colour3D company)
	{
		const SpriteLook &look = GetSpriteLook(c.image);
		Body b;
		b.x0 = static_cast<float>(c.x) / TILE_SIZE - this->x;
		b.y0 = static_cast<float>(c.y) / TILE_SIZE - this->y;
		b.x1 = b.x0 + static_cast<float>(c.dx) / TILE_SIZE;
		b.y1 = b.y0 + static_cast<float>(c.dy) / TILE_SIZE;
		b.z = static_cast<float>(c.z) / TILE_SIZE;
		/* The boxes are often higher than what is drawn. The drawing also covers the ground of the building. */
		float height = look.valid ? std::min(c.dz * 1.3f, look.height - (c.dx + c.dy) * 0.55f) : c.dz;
		b.height = std::max(0.0f, height / TILE_SIZE);
		/* Averages are dull. */
		float grey = (look.colour.r + look.colour.g + look.colour.b) / 3.0f;
		auto lively = [&](uint8_t v) { return static_cast<uint32_t>(Clamp(grey * 1.25f + (v - grey) * 1.7f + 18, 40.0f, 245.0f)); };
		b.colour = Colour3D{lively(look.colour.r) << 16 | lively(look.colour.g) << 8 | lively(look.colour.b)};
		if (look.company > 0.12f) b.colour = b.colour.Mix(company, std::min(1.0f, look.company * 1.5f));
		return b;
	}

	void Windows(const Body &b, float floor)
	{
		if (!this->detailed) return;
		static constexpr float D = 0.008f;
		int floors = std::min(40, static_cast<int>((b.height + 0.04f) / floor));
		for (int i = 0; i < floors; i++) {
			float z0 = b.z + i * floor + floor * 0.35f, z1 = z0 + floor * 0.42f;
			auto row = [&](bool along_x, float fixed, Vec3 normal, float from, float to) {
				int n = std::max(1, static_cast<int>((to - from) / 0.2f));
				/* High buildings have continuous rows of windows. */
				if (floors > 6) n = 1;
				float step = (to - from) / n, margin = step * (floors > 6 ? 0.06f : 0.24f);
				for (int j = 0; j < n; j++) {
					float a = from + j * step + margin, e = from + (j + 1) * step - margin;
					Colour3D glass = GLASS.Shaded(0.8f + 0.3f * Random01(seed, i * 16 + j, static_cast<uint32_t>(fixed * 100)));
					if (along_x) {
						this->shapes.Quad({a, fixed, z0}, {e, fixed, z0}, {e, fixed, z1}, {a, fixed, z1}, glass, normal);
					} else {
						this->shapes.Quad({fixed, a, z0}, {fixed, e, z0}, {fixed, e, z1}, {fixed, a, z1}, glass, normal);
					}
				}
			};
			row(true, b.y0 - D, {0, -1, 0}, b.x0, b.x1);
			row(true, b.y1 + D, {0, 1, 0}, b.x0, b.x1);
			row(false, b.x0 - D, {-1, 0, 0}, b.y0, b.y1);
			row(false, b.x1 + D, {1, 0, 0}, b.y0, b.y1);
		}
	}

	/** Low wall around a flat roof. */
	void RoofEdge(const Body &b, Colour3D colour)
	{
		static constexpr float W = 0.03f;
		float z0 = b.z + b.height, z1 = z0 + 0.05f;
		this->shapes.Box(b.x0, b.y0, b.x1, b.y0 + W, z0, z1, colour);
		this->shapes.Box(b.x0, b.y1 - W, b.x1, b.y1, z0, z1, colour);
		this->shapes.Box(b.x0, b.y0, b.x0 + W, b.y1, z0, z1, colour);
		this->shapes.Box(b.x1 - W, b.y0, b.x1, b.y1, z0, z1, colour);
	}

	/** Coloured awnings above the street, on the sides that are near a road. */
	void Shopfront(const Body &b, uint32_t look)
	{
		static constexpr std::array<Colour3D, 5> awnings{0xD8453A, 0x2F7DC4, 0x3E9B57, 0xE8A52C, 0xF1EEE4};
		Colour3D colour = awnings[look / 256 % awnings.size()];
		float z = b.z + 0.17f;
		auto is_road = [&](int dx, int dy) {
			uint nx = x + dx, ny = y + dy;
			return nx < Map::SizeX() && ny < Map::SizeY() && IsTileType(TileXY(nx, ny), TileType::Road);
		};
		if (is_road(0, -1)) this->shapes.Box(b.x0 + 0.05f, b.y0 - 0.05f, b.x1 - 0.05f, b.y0, z, z + 0.03f, colour);
		if (is_road(0, 1)) this->shapes.Box(b.x0 + 0.05f, b.y1, b.x1 - 0.05f, b.y1 + 0.05f, z, z + 0.03f, colour);
		if (is_road(-1, 0)) this->shapes.Box(b.x0 - 0.05f, b.y0 + 0.05f, b.x0, b.y1 - 0.05f, z, z + 0.03f, colour);
		if (is_road(1, 0)) this->shapes.Box(b.x1, b.y0 + 0.05f, b.x1 + 0.05f, b.y1 - 0.05f, z, z + 0.03f, colour);
	}

	void BuildHouse()
	{
		bool snow = IsSnowAt(tile);
		auto parts = this->Capture();
		bool tall = false;
		for (const CapturedSprite &c : parts) tall |= c.dz > 22;
		if (tall) this->Ground(PAVEMENT); else this->Ground();
		this->shapes.material = Material3D::Building;

		static constexpr std::array<Colour3D, 7> walls{0xF4E6CE, 0xE9C49F, 0xD98E6A, 0xF1EEE4, 0xBCD0CC, 0xE6D3A3, 0xC97B5E};
		static constexpr std::array<Colour3D, 5> roofs{0xBC4A32, 0x8F4034, 0x5C6B78, 0xA85A3A, 0x6E4B3E};
		const HouseSpec *spec = HouseSpec::Get(GetHouseType(tile));
		uint32_t look = Hash(GetHouseType(tile), GetTownIndex(tile).base(), TileHash2Bit(x, y));

		for (const CapturedSprite &c : parts) {
			Body b = this->GetBody(c, {0xFFFFFF});
			if (b.height < 0.08f) continue;
			float inset = 0.05f;
			b.x0 = std::max(b.x0, 0.0f) + inset;
			b.y0 = std::max(b.y0, 0.0f) + inset;
			b.x1 = std::min(b.x1, 1.0f) - inset;
			b.y1 = std::min(b.y1, 1.0f) - inset;
			if (b.x1 - b.x0 < 0.1f || b.y1 - b.y0 < 0.1f) continue;

			if (!IsHouseCompleted(tile)) {
				/* Under construction. */
				this->shapes.Box(b.x0, b.y0, b.x1, b.y1, b.z, b.z + b.height, {0xB99B72}, {0x8C7350});
				if (this->detailed) {
					for (float px : {b.x0 - 0.02f, b.x1 + 0.02f}) for (float py : {b.y0 - 0.02f, b.y1 + 0.02f}) this->shapes.Box(px - 0.01f, py - 0.01f, px + 0.01f, py + 0.01f, b.z, b.z + b.height + 0.15f, {0xD9A441});
				}
				continue;
			}

			Colour3D wall = b.colour.Mix(walls[look % walls.size()], 0.8f);
			Colour3D roof = snow ? SNOW : roofs[look / 16 % roofs.size()];
			if (spec->building_flags.Test(BuildingFlag::IsStadium)) {
				this->Patch(0.02f, 0.02f, 0.98f, 0.98f, 0.01f, {0x5FA848}, surface);
				continue;
			}
			if (spec->building_flags.Test(BuildingFlag::IsChurch)) {
				this->shapes.Box(b.x0, 0.3f, b.x1, 0.7f, b.z, b.z + 0.4f, {0xE8E2D2});
				this->shapes.Gable(b.x0, 0.3f, b.x1, 0.7f, b.z + 0.4f, 0.3f, roof, {0xE8E2D2});
				this->shapes.Box(b.x0, 0.36f, b.x0 + 0.28f, 0.64f, b.z, b.z + 0.85f, {0xE8E2D2});
				this->shapes.Round(b.x0 + 0.14f, 0.5f, b.z + 0.85f, b.z + 1.5f, 0.2f, 0, 4, roof, 0.7853982f);
				continue;
			}

			if (b.height > 1.25f) {
				/* Tower on a base. */
				float base_height = 0.3f;
				this->shapes.Box(b.x0 - 0.02f, b.y0 - 0.02f, b.x1 + 0.02f, b.y1 + 0.02f, b.z, b.z + base_height, wall.Shaded(0.82f));
				if (this->detailed) this->Shopfront(b, look);
				Body top = b;
				if (b.height > 2.0f && HasBit(look, 7)) {
					/* Narrower towards the top. */
					float lower = b.height * 0.55f;
					Body low = b;
					low.z += base_height;
					low.height = lower - base_height;
					low.x0 += 0.02f; low.y0 += 0.02f; low.x1 -= 0.02f; low.y1 -= 0.02f;
					this->shapes.Box(low.x0, low.y0, low.x1, low.y1, low.z, low.z + low.height, wall, roofs[2]);
					this->Windows(low, 0.2f);
					base_height = lower;
					top.x0 += 0.08f; top.y0 += 0.08f; top.x1 -= 0.08f; top.y1 -= 0.08f;
				}
				top.x0 += 0.05f; top.y0 += 0.05f; top.x1 -= 0.05f; top.y1 -= 0.05f;
				top.z += base_height;
				top.height -= base_height;
				this->shapes.Box(top.x0, top.y0, top.x1, top.y1, top.z, top.z + top.height, wall, roofs[2]);
				this->Windows(top, 0.2f);
				float mx = (top.x0 + top.x1) / 2, my = (top.y0 + top.y1) / 2;
				this->shapes.Box(mx - 0.14f, my - 0.12f, mx + 0.1f, my + 0.12f, top.z + top.height, top.z + top.height + 0.1f, {0x7C878C});
				if (b.height > 2.6f) this->shapes.Box(mx - 0.012f, my - 0.012f, mx + 0.012f, my + 0.012f, top.z + top.height, top.z + top.height + 0.5f, {0x7C878C});
			} else if (b.height > 0.75f || spec->population > 60) {
				/* Block of flats, offices. */
				float top = b.z + b.height;
				this->shapes.Box(b.x0, b.y0, b.x1, b.y1, b.z, top, wall, roof.Mix({0x8B8F8C}, 0.6f));
				this->Windows(b, 0.2f);
				if (this->detailed) this->Shopfront(b, look);
				switch (look / 64 % 3) {
					case 0:
						/* Tiled roof. */
						this->shapes.Gable(b.x0, b.y0, b.x1, b.y1, top, 0.22f, roof, wall);
						break;

					case 1:
						/* Garden on the roof. */
						this->RoofEdge(b, wall.Shaded(1.06f));
						if (!snow) this->shapes.Box(b.x0 + 0.1f, b.y0 + 0.1f, b.x1 - 0.1f, b.y1 - 0.1f, top, top + 0.02f, {0x78B052});
						break;

					default:
						this->RoofEdge(b, wall.Shaded(1.06f));
						this->shapes.Box(b.x0 + 0.15f, b.y0 + 0.15f, b.x0 + 0.35f, b.y0 + 0.4f, top, top + 0.09f, {0x9AA3A5});
						if (this->detailed) this->shapes.Round(b.x1 - 0.2f, b.y1 - 0.2f, top, top + 0.16f, 0.07f, 0.07f, 8, {0x8C6A4E});
						break;
				}
			} else {
				/* Houses with a garden. */
				b.x0 += 0.08f; b.y0 += 0.08f; b.x1 -= 0.08f; b.y1 -= 0.08f;
				if (HasBit(look, 9)) { b.x0 += 0.08f; b.x1 -= 0.06f; } else { b.y0 += 0.08f; b.y1 -= 0.06f; }
				float h = Clamp(b.height * 0.6f, 0.2f, 0.42f);
				b.height = h;
				this->shapes.Box(b.x0, b.y0, b.x1, b.y1, b.z, b.z + h, wall);
				this->shapes.Gable(b.x0, b.y0, b.x1, b.y1, b.z + h, 0.2f + 0.06f * Random01(look), roof, wall);
				this->Windows(b, 0.2f);
				if (this->detailed) {
					this->shapes.Box(b.x0 + 0.1f, b.y0 + 0.1f, b.x0 + 0.17f, b.y0 + 0.17f, b.z + h, b.z + h + 0.28f, {0x8F5B47});
					if (HasBit(look, 11)) {
						this->shapes.material = Material3D::Plant;
						this->Broadleaf(0.12f, 0.88f, surface.At(0.12f, 0.88f), 0.45f, {0x5AA34A});
						this->shapes.material = Material3D::Building;
					}
				}
			}
		}
	}

	/** Buildings as the 2D graphics have them, for everything without a model of its own. */
	void BuildCaptured(Colour3D company, float mix = 0, float scale = 1)
	{
		this->shapes.material = Material3D::Building;
		for (const CapturedSprite &c : this->Capture()) {
			Body b = this->GetBody(c, company);
			float w = b.x1 - b.x0, d = b.y1 - b.y0;
			b.height *= scale;
			if (b.height < 0.05f || w < 0.03f || d < 0.03f) continue;
			if (std::min(w, d) < 0.15f && std::max(w, d) > 0.6f) {
				/* Fences and walls. */
				this->shapes.Box(b.x0, b.y0, b.x1, b.y1, b.z, b.z + std::min(b.height, 0.13f), {0xB9C0C2});
				continue;
			}
			Colour3D wall = b.colour.Mix(company, mix);
			/* Large walls in bright colours hurt the eyes. */
			if (IsTileType(tile, TileType::Industry)) wall = wall.Mix(Colour3D{0xCFC8BA}, 0.5f);
			if (b.height > 1.1f && w < 0.75f && d < 0.75f) {
				/* Chimneys and masts. */
				float mx = (b.x0 + b.x1) / 2, my = (b.y0 + b.y1) / 2, r = std::min(w, d) * 0.36f;
				this->shapes.Round(mx, my, b.z, b.z + b.height, r, r * 0.65f, this->detailed ? 10 : 5, wall);
				if (this->detailed) this->shapes.Round(mx, my, b.z + b.height * 0.86f, b.z + b.height * 0.93f, r * 0.76f, r * 0.74f, 10, {0xC0432F});
				continue;
			}
			float inset = std::min({0.05f, w / 6, d / 6});
			b.x0 += inset; b.y0 += inset; b.x1 -= inset; b.y1 -= inset;
			this->shapes.Box(b.x0, b.y0, b.x1, b.y1, b.z, b.z + b.height, wall, wall.Shaded(0.8f));
			if (b.height < 0.16f || w < 0.4f || d < 0.4f) continue;
			if (b.height < 0.65f) {
				/* Workshops have slanted roofs. */
				this->shapes.Gable(b.x0, b.y0, b.x1, b.y1, b.z + b.height, 0.13f, wall.Mix({0x6B767A}, 0.55f), wall);
			} else {
				this->Windows(b, 0.3f);
				this->shapes.Box(b.x0 + 0.1f, b.y0 + 0.1f, b.x0 + 0.3f, b.y0 + 0.3f, b.z + b.height, b.z + b.height + 0.12f, {0x8E989B});
			}
		}
		this->shapes.material = Material3D::Land;
	}

	static constexpr Colour3D WOOD{0xB98A58};
	static constexpr Colour3D METAL{0xB9C2C4};
	static constexpr Colour3D RUST{0xA4553A};
	static constexpr Colour3D BRICK{0xB5654A};
	static constexpr Colour3D CREAM{0xEFE7D3};

	/** Hall with a slanted roof, a gate and windows. */
	void Hall(float x0, float y0, float x1, float y1, float height, Colour3D wall, Colour3D roof)
	{
		float z = surface.Low();
		if (IsSnowAt(tile)) roof = SNOW;
		this->shapes.Box(x0, y0, x1, y1, z, z + height, wall);
		this->shapes.Gable(x0, y0, x1, y1, z + height, 0.45f * std::min(x1 - x0, y1 - y0), roof, wall);
		if (!this->detailed) return;
		float my = (y0 + y1) / 2, mx = (x0 + x1) / 2, door = std::min(0.26f, height * 0.75f);
		if (x1 - x0 >= y1 - y0) {
			this->shapes.Quad({x1 + 0.006f, my - 0.12f, z}, {x1 + 0.006f, my + 0.12f, z}, {x1 + 0.006f, my + 0.12f, z + door}, {x1 + 0.006f, my - 0.12f, z + door}, wall.Shaded(0.5f), {1, 0, 0});
		} else {
			this->shapes.Quad({mx - 0.12f, y1 + 0.006f, z}, {mx + 0.12f, y1 + 0.006f, z}, {mx + 0.12f, y1 + 0.006f, z + door}, {mx - 0.12f, y1 + 0.006f, z + door}, wall.Shaded(0.5f), {0, 1, 0});
		}
	}

	/** Factory hall; its roof looks like the teeth of a saw. */
	void SawtoothHall(float height, Colour3D wall, Colour3D roof)
	{
		float z = surface.Low();
		if (IsSnowAt(tile)) roof = SNOW;
		static constexpr float A = 0.03f, B = 0.97f;
		this->shapes.Box(A, A, B, B, z, z + height, wall);
		this->Windows({A, A, B, B, z, height, wall}, 0.3f);
		float top = z + height;
		for (int i = 0; i < 3; i++) {
			float a = A + i * (B - A) / 3, b = A + (i + 1) * (B - A) / 3;
			this->shapes.Flat({a, A, top}, {a, B, top}, {b, B, top + 0.17f}, {b, A, top + 0.17f}, roof);
			this->shapes.Quad({b, A, top}, {b, B, top}, {b, B, top + 0.17f}, {b, A, top + 0.17f}, GLASS, {1, 0, 0});
			Vec3 inside{(a + b) / 2, 0.5f, top};
			this->shapes.Triangle({a, A, top}, {b, A, top}, {b, A, top + 0.17f}, wall, inside);
			this->shapes.Triangle({a, B, top}, {b, B, top}, {b, B, top + 0.17f}, wall, inside);
		}
	}

	void Chimney(float px, float py, float height, float r, Colour3D colour)
	{
		float z = surface.Low();
		int sides = this->detailed ? 10 : 5;
		this->shapes.Round(px, py, z, z + height, r, r * 0.65f, sides, colour);
		if (this->detailed) this->shapes.Round(px, py, z + height * 0.86f, z + height * 0.94f, r * 0.76f, r * 0.74f, sides, {0xC0432F});
	}

	void Tank(float px, float py, float r, float height, Colour3D colour)
	{
		float z = surface.Low();
		int sides = this->detailed ? 14 : 7;
		this->shapes.Round(px, py, z, z + height, r, r, sides, colour);
		this->shapes.Round(px, py, z + height, z + height + r * 0.25f, r, r * 0.2f, sides, colour.Shaded(1.06f));
	}

	/** Heap of coal, ore and the like. */
	void Heap(float px, float py, float r, Colour3D colour)
	{
		float z = surface.Low();
		this->shapes.Round(px, py, z, z + r * 0.75f, r, r * 0.12f, this->detailed ? 8 : 5, colour, px * 9);
	}

	/** Trunks that wait for transport. */
	void Logs(float x0, float y0, int n, Colour3D colour)
	{
		float z = surface.Low();
		static constexpr float R = 0.045f;
		for (int row = 0; row < 2; row++) {
			for (int i = 0; i < n - row; i++) {
				float a = y0 + (i + row * 0.5f) * R * 2.1f, b = z + row * R * 1.9f;
				this->shapes.Box(x0, a, x0 + 0.5f, a + R * 2, b, b + R * 2, colour.Shaded(0.9f + 0.2f * Random01(seed, i, row)));
			}
		}
	}

	/** Tower with the wheel above the shaft of a mine. */
	void Headframe(Colour3D colour)
	{
		float z = surface.Low();
		static constexpr float H = 1.15f;
		this->shapes.Box(0.25f, 0.3f, 0.75f, 0.7f, z, z + 0.25f, CREAM, {0x7C878C});
		for (float px : {0.32f, 0.68f}) for (float py : {0.36f, 0.64f}) this->shapes.Box(px - 0.03f, py - 0.03f, px + 0.03f, py + 0.03f, z, z + H, colour);
		for (float h : {0.5f, 0.8f}) this->shapes.Box(0.3f, 0.34f, 0.7f, 0.66f, z + h, z + h + 0.04f, colour);
		this->shapes.Box(0.24f, 0.3f, 0.76f, 0.7f, z + H, z + H + 0.05f, colour);
		/* The wheel. */
		static constexpr int N = 10;
		for (int i = 0; i < N; i++) {
			float a = 6.2831853f * i / N, b = 6.2831853f * (i + 1) / N, r = 0.2f, m = z + H + 0.2f;
			this->shapes.Flat({0.5f + r * std::cos(a), 0.47f, m + r * std::sin(a)}, {0.5f + r * std::cos(b), 0.47f, m + r * std::sin(b)}, {0.5f + r * std::cos(b), 0.53f, m + r * std::sin(b)}, {0.5f + r * std::cos(a), 0.53f, m + r * std::sin(a)}, colour);
			for (float side : {0.47f, 0.53f}) {
				float q = r * 0.78f;
				this->shapes.Flat({0.5f + q * std::cos(a), side, m + q * std::sin(a)}, {0.5f + q * std::cos(b), side, m + q * std::sin(b)}, {0.5f + r * std::cos(b), side, m + r * std::sin(b)}, {0.5f + r * std::cos(a), side, m + r * std::sin(a)}, DARK);
			}
		}
		/* Its spokes. */
		this->shapes.Box(0.31f, 0.49f, 0.69f, 0.51f, z + H + 0.19f, z + H + 0.21f, DARK);
		this->shapes.Box(0.49f, 0.49f, 0.51f, 0.51f, z + H + 0.02f, z + H + 0.38f, DARK);
	}

	/** Pump that nods. */
	void Pumpjack()
	{
		float z = surface.Low();
		this->shapes.Box(0.15f, 0.4f, 0.85f, 0.6f, z, z + 0.05f, CONCRETE);
		for (float py : {0.43f, 0.55f}) this->shapes.Box(0.46f, py, 0.52f, py + 0.03f, z, z + 0.5f, RUST);
		this->shapes.Box(0.2f, 0.47f, 0.8f, 0.53f, z + 0.48f, z + 0.55f, {0xE0A030});
		this->shapes.Box(0.16f, 0.46f, 0.24f, 0.54f, z + 0.36f, z + 0.58f, {0xE0A030});
		this->shapes.Box(0.18f, 0.49f, 0.2f, 0.51f, z, z + 0.4f, DARK);
		this->shapes.Box(0.7f, 0.43f, 0.82f, 0.57f, z + 0.05f, z + 0.3f, DARK);
	}

	/** Rows of plants that all look the same. */
	void Plantation(int rows, float size, Colour3D leaves, Colour3D fruit)
	{
		this->shapes.material = Material3D::Plant;
		for (int i = 0; i < rows; i++) {
			for (int j = 0; j < rows; j++) {
				float px = (i + 0.5f) / rows, py = (j + 0.5f) / rows, z = surface.At(px, py);
				float s = size * (0.9f + 0.2f * Random01(seed, i, j));
				this->Broadleaf(px, py, z, s, leaves.Shaded(0.92f + 0.16f * Random01(seed, i, j + 9)));
				if (!this->detailed) continue;
				for (int k = 0; k < 3; k++) {
					float a = k * 2.1f + i + j, r = 0.24f * s;
					this->shapes.Box(px + r * std::cos(a) - 0.02f, py + r * std::sin(a) - 0.02f, px + r * std::cos(a) + 0.02f, py + r * std::sin(a) + 0.02f, z + 0.4f * s, z + 0.4f * s + 0.04f, fruit);
				}
			}
		}
	}

	/** Where trees grow for their wood: dense, with some trunks that were cut. */
	void LoggingForest(bool sweets, bool cut)
	{
		static constexpr std::array<Colour3D, 4> candy{0xF5A3C0, 0xF7C6DA, 0xF08FB4, 0xFBE0EA};
		uint stage = IsIndustryCompleted(tile) ? 3 : GetIndustryConstructionStage(tile);
		/* The edges of the forest are where the work is done. */
		const Industry *ind = Industry::GetByTile(tile);
		auto inside = [&](int dx, int dy) {
			TileIndex t = TileXY(Clamp<int>(x + dx, 0, Map::MaxX()), Clamp<int>(y + dy, 0, Map::MaxY()));
			return ind->TileBelongsToIndustry(t);
		};
		bool work = !sweets && (cut || (!inside(1, 0) && (y % 3) == 0));
		if (cut) stage = 0;
		this->shapes.material = Material3D::Plant;
		int n = this->detailed ? 4 : 3;
		for (int i = 0; i < n; i++) {
			for (int j = 0; j < n; j++) {
				float px = (i + 0.5f + 0.7f * (Random01(seed, i, j) - 0.5f)) / n, py = (j + 0.5f + 0.7f * (Random01(seed, i, j + 5) - 0.5f)) / n;
				if (work && px > 0.4f) continue;
				float z = surface.At(px, py), size = (0.85f + 0.45f * Random01(seed, i, j + 10)) * (0.4f + 0.2f * stage);
				float tint = 0.86f + 0.26f * Random01(seed, i, j + 15);
				if (sweets) {
					this->shapes.Round(px, py, z, z + 0.4f * size, 0.02f, 0.02f, 4, {0xFFFFFF});
					this->shapes.Round(px, py, z + 0.3f * size, z + 0.55f * size, 0.08f * size, 0.2f * size, 6, candy[(i + j) % 4].Shaded(tint));
					this->shapes.Round(px, py, z + 0.55f * size, z + 0.8f * size, 0.2f * size, 0.05f * size, 6, candy[(i + j) % 4].Shaded(tint * 1.05f));
				} else if (Hash(seed, i, j) % 5 == 0) {
					this->Broadleaf(px, py, z, size, Colour3D{0x4C8F45}.Shaded(tint));
				} else {
					Colour3D c = Colour3D{0x35784A}.Shaded(tint);
					if (IsSnowAt(tile)) c = c.Mix(SNOW, 0.35f);
					this->Conifer(px, py, z, size * 1.15f, c);
				}
			}
		}
		this->shapes.material = Material3D::Building;
		if (!work) return;
		this->Logs(0.45f, 0.1f, 4, {0x9A6B43});
		if (!this->detailed) return;
		for (int i = 0; i < 3; i++) {
			float px = 0.5f + 0.4f * Random01(seed, i, 20), py = 0.62f + 0.3f * Random01(seed, i, 21);
			this->shapes.Round(px, py, surface.At(px, py), surface.At(px, py) + 0.07f, 0.05f, 0.045f, 6, {0xC79A66});
		}
	}

	/** Bank with columns. */
	void Bank()
	{
		float z = surface.Low();
		static constexpr Colour3D WALL{0xE9E2CF};
		this->shapes.Box(0, 0, 1, 1, z, z + 0.08f, {0xD5CDB8});
		this->shapes.Box(0.1f, 0.1f, 0.9f, 0.9f, z + 0.08f, z + 0.72f, WALL);
		for (int i = 0; i < 5; i++) {
			float a = 0.08f + i * 0.21f;
			this->shapes.Round(a, 0.95f, z + 0.08f, z + 0.68f, 0.035f, 0.03f, 8, WALL);
			this->shapes.Round(0.95f, a, z + 0.08f, z + 0.68f, 0.035f, 0.03f, 8, WALL);
		}
		this->shapes.Box(0, 0, 1, 1, z + 0.68f, z + 0.78f, WALL.Shaded(1.04f));
		this->shapes.Gable(0.04f, 0.04f, 0.96f, 0.96f, z + 0.78f, 0.2f, {0x6F9A86}, WALL);
	}

	/** Crates, barrels and vehicles in the yard. */
	void Yard(Colour3D goods)
	{
		if (!this->detailed) return;
		float z = surface.Low();
		for (int i = 0; i < 5; i++) {
			float px = 0.15f + 0.65f * Random01(seed, i, 30), py = 0.15f + 0.65f * Random01(seed, i, 31), h = 0.08f + 0.07f * Random01(seed, i, 32);
			this->shapes.Box(px, py, px + 0.13f, py + 0.13f, z, z + h, goods.Shaded(0.85f + 0.3f * Random01(seed, i, 33)));
		}
	}

	/** Open mine: steps down to a dark floor, with heaps on the sides. */
	void OpenPit(Colour3D rock, Colour3D ore)
	{
		const Industry *ind = Industry::GetByTile(tile);
		uint px = x - TileX(ind->location.tile), py = y - TileY(ind->location.tile);
		bool edge = px == 0 || py == 0 || px + 1 >= ind->location.w || py + 1 >= ind->location.h;
		if (px == 0 && py == 0) {
			this->Headframe(RUST);
		} else if (px == 0 && py + 1 >= ind->location.h) {
			this->Hall(0.1f, 0.15f, 0.9f, 0.85f, 0.35f, METAL, RUST);
		} else if (edge) {
			for (int i = 0; i < 3; i++) this->Heap(0.22f + 0.28f * i, 0.3f + 0.4f * Random01(seed, i), 0.16f + 0.12f * Random01(seed, i, 1), (Hash(seed, i) % 2 == 0 ? rock : ore).Shaded(0.9f + 0.2f * Random01(seed, i, 2)));
		} else {
			this->Patch(0, 0, 1, 1, 0.005f, rock.Shaded(0.55f), surface);
			this->Patch(0.15f, 0.15f, 0.85f, 0.85f, 0.01f, rock.Shaded(0.4f), surface);
			if (Hash(seed) % 2 == 0) {
				/* Digger. */
				float z = surface.Low();
				this->shapes.Box(0.35f, 0.4f, 0.65f, 0.6f, z + 0.05f, z + 0.22f, {0xE8B62C});
				this->shapes.Box(0.33f, 0.36f, 0.67f, 0.64f, z, z + 0.06f, DARK);
				this->shapes.Box(0.62f, 0.47f, 0.9f, 0.53f, z + 0.2f, z + 0.25f, {0xE8B62C});
			} else {
				this->Heap(0.5f, 0.5f, 0.2f, ore);
			}
		}
	}

	/** What the industry has on this tile. */
	void IndustryModel(IndustryGfx gfx)
	{
		static constexpr Colour3D COAL{0x33373A};
		float z = surface.Low();
		switch (gfx) {
			/* Coal mine. */
			case 0: case 1: this->Headframe(RUST); break;
			case 2: this->Hall(0.1f, 0.15f, 0.9f, 0.85f, 0.4f, BRICK, {0x5C6B78}); break;
			case 3: this->SawtoothHall(0.35f, BRICK, {0x5C6B78}); break;
			case 4: case 5: case 6:
				this->Heap(0.35f, 0.4f, 0.3f, COAL);
				this->Heap(0.7f, 0.65f, 0.24f, COAL.Shaded(1.2f));
				break;

			/* Power station. */
			case 7: {
				/* Cooling tower. */
				int sides = this->detailed ? 16 : 8;
				this->shapes.Round(0.5f, 0.5f, z, z + 0.75f, 0.45f, 0.29f, sides, {0xDDDAD0});
				this->shapes.Round(0.5f, 0.5f, z + 0.75f, z + 1.15f, 0.29f, 0.33f, sides, {0xDDDAD0});
				this->shapes.Round(0.5f, 0.5f, z + 1.15f, z + 1.152f, 0.28f, 0.28f, sides, {0x6B7478});
				break;
			}
			case 8:
				this->Chimney(0.5f, 0.35f, 1.9f, 0.14f, {0xD8CFC0});
				this->shapes.Box(0.1f, 0.6f, 0.9f, 0.95f, z, z + 0.4f, BRICK);
				break;
			case 9: this->SawtoothHall(0.55f, BRICK, {0x5C6B78}); break;
			case 10:
				/* Transformers. */
				for (float a : {0.25f, 0.7f}) {
					this->shapes.Box(a - 0.12f, 0.3f, a + 0.12f, 0.7f, z, z + 0.25f, {0x7C9A8A});
					for (float b : {0.38f, 0.5f, 0.62f}) this->shapes.Round(a, b, z + 0.25f, z + 0.42f, 0.025f, 0.02f, 5, {0xC0432F});
				}
				break;

			/* Sawmill and lumber mill. */
			case 11: case 12: case 125: case 126: this->Hall(0.05f, 0.12f, 0.95f, 0.88f, 0.35f, WOOD, {0x8F4034}); break;
			case 13: case 14: case 127:
				this->Logs(0.1f, 0.1f, 4, {0x9A6B43});
				this->Logs(0.35f, 0.58f, 3, {0xC79A66});
				break;
			case 15: case 128:
				for (float a : {0.12f, 0.55f}) for (float b : {0.15f, 0.55f}) this->shapes.Box(a, b, a + 0.33f, b + 0.28f, z, z + 0.12f + 0.12f * Random01(seed, a * 9, b * 9), {0xDDB57C});
				break;

			case 16: case 17: this->LoggingForest(false, gfx == 17); break;
			case 129: case 130: this->LoggingForest(true, gfx == 130); break;

			/* Oil refinery. */
			case 18: this->Tank(0.5f, 0.5f, 0.4f, 0.42f, {0xF1F1EC}); break;
			case 19:
				for (float a : {0.25f, 0.5f, 0.75f}) this->shapes.Round(a, 0.4f, z, z + 0.7f + a * 0.6f, 0.08f, 0.08f, 8, METAL);
				this->shapes.Box(0.1f, 0.62f, 0.9f, 0.68f, z + 0.2f, z + 0.26f, {0xD9A441});
				this->shapes.Box(0.1f, 0.74f, 0.9f, 0.8f, z + 0.12f, z + 0.18f, {0x5A8FB0});
				break;
			case 20:
				for (float a : {0.27f, 0.73f}) for (float b : {0.27f, 0.73f}) this->Tank(a, b, 0.18f, 0.3f, {0xDCE1E1});
				break;
			case 21:
				this->Chimney(0.5f, 0.5f, 1.5f, 0.08f, METAL);
				this->shapes.Box(0.2f, 0.2f, 0.4f, 0.8f, z, z + 0.3f, {0xE9D9B0});
				break;
			case 22: this->Hall(0.1f, 0.15f, 0.9f, 0.85f, 0.35f, CREAM, {0x5C6B78}); break;
			case 23:
				for (float a : {0.2f, 0.4f, 0.6f, 0.8f}) this->shapes.Box(0.05f, a - 0.03f, 0.95f, a + 0.03f, z + 0.1f, z + 0.16f, a < 0.5f ? Colour3D{0xD9A441} : METAL);
				break;

			case 29: case 30: case 31: case 32: this->Pumpjack(); break;

			/* Farms. */
			case 33:
				this->Hall(0.15f, 0.2f, 0.85f, 0.75f, 0.32f, CREAM, {0xBC4A32});
				break;
			case 34: this->Hall(0.08f, 0.15f, 0.92f, 0.85f, 0.38f, {0xB5402F}, {0x6E4B3E}); break;
			case 35:
				for (float a : {0.28f, 0.68f}) {
					this->shapes.Round(a, 0.5f, z, z + 0.8f, 0.17f, 0.17f, this->detailed ? 12 : 6, {0xDCE1E1});
					this->shapes.Round(a, 0.5f, z + 0.8f, z + 0.92f, 0.17f, 0.03f, this->detailed ? 12 : 6, RUST);
				}
				break;
			case 36: this->Hall(0.2f, 0.1f, 0.8f, 0.9f, 0.25f, WOOD, {0x8F4034}); break;
			case 37: case 38:
				/* Bales of straw. */
				for (int i = 0; i < 6; i++) {
					float px = 0.2f + 0.3f * (i % 3), py = 0.3f + 0.4f * (i / 3);
					this->shapes.Round(px, py, z, z + 0.13f, 0.09f, 0.09f, 8, {0xE2C35B});
				}
				break;

			/* Factories; also those of the tropics and of toyland. */
			case 39: case 42: case 121: case 124: this->SawtoothHall(0.42f, BRICK, {0x5C6B78}); break;
			case 40: case 122:
				this->SawtoothHall(0.42f, CREAM, {0x5C6B78});
				break;
			case 41: case 123:
				this->Hall(0.05f, 0.4f, 0.95f, 0.95f, 0.36f, BRICK, {0x5C6B78});
				this->Chimney(0.3f, 0.2f, 1.35f, 0.1f, BRICK);
				this->Tank(0.72f, 0.2f, 0.14f, 0.32f, METAL);
				break;

			/* Printing works. */
			case 43: case 46: this->SawtoothHall(0.45f, {0xD9DFE0}, {0x3F6E8F}); break;
			case 44: this->Hall(0.05f, 0.1f, 0.95f, 0.9f, 0.45f, {0xD9DFE0}, {0x3F6E8F}); break;
			case 45:
				/* Rolls of paper. */
				for (float a : {0.2f, 0.5f, 0.8f}) for (float b : {0.3f, 0.7f}) this->shapes.Round(a, b, z, z + 0.18f, 0.1f, 0.1f, 10, {0xF6F4EC});
				break;

			case 47: case 48: this->Headframe({0xB87440}); break;
			case 49:
				this->Chimney(0.5f, 0.4f, 1.4f, 0.11f, {0xC98B5A});
				this->shapes.Box(0.15f, 0.6f, 0.85f, 0.92f, z, z + 0.3f, CREAM, RUST);
				break;
			case 50: this->Hall(0.08f, 0.15f, 0.92f, 0.85f, 0.35f, {0xC98B5A}, {0x6E7F72}); break;
			case 51:
				this->Heap(0.35f, 0.4f, 0.28f, {0xB9703E});
				this->Heap(0.72f, 0.66f, 0.2f, {0x6F9A7F});
				break;

			/* Steel mill. */
			case 52: case 53:
				/* Blast furnace. */
				this->shapes.Round(0.5f, 0.5f, z, z + 0.5f, 0.24f, 0.32f, 10, {0x6B5A52});
				this->shapes.Round(0.5f, 0.5f, z + 0.5f, z + 1.3f, 0.32f, 0.16f, 10, {0x7C6A60});
				this->shapes.Box(0.46f, 0.7f, 0.54f, 0.95f, z, z + 0.9f, RUST);
				break;
			case 54: case 55:
				this->SawtoothHall(0.45f, {0x8FA0A8}, {0x4F5F69});
				break;
			case 56: this->Hall(0.02f, 0.12f, 0.98f, 0.88f, 0.42f, {0x8FA0A8}, {0x4F5F69}); break;
			case 57:
				/* Coils and beams of steel. */
				for (float b : {0.15f, 0.3f, 0.45f}) this->shapes.Box(0.1f, b, 0.9f, b + 0.08f, z, z + 0.1f, {0x9FB0B8});
				for (float a : {0.25f, 0.55f, 0.82f}) this->shapes.Round(a, 0.75f, z, z + 0.16f, 0.11f, 0.11f, 10, {0x7F95A0});
				break;

			case 58: case 59: case 89: case 90: this->Bank(); break;

			/* Food processing plant. */
			case 60: this->SawtoothHall(0.38f, {0xF3EBDD}, {0x5E9A72}); break;
			case 61: this->Hall(0.05f, 0.1f, 0.95f, 0.9f, 0.4f, {0xF3EBDD}, {0x5E9A72}); break;
			case 62:
				for (float a : {0.25f, 0.72f}) for (float b : {0.28f, 0.72f}) this->Tank(a, b, 0.17f, 0.65f, METAL);
				break;
			case 63: this->Yard({0xD98E4A}); break;

			/* Paper mill. */
			case 64: case 65: case 69: this->SawtoothHall(0.42f, {0xD8D2C0}, {0x6B7A66}); break;
			case 66: this->Logs(0.15f, 0.1f, 4, {0x9A6B43}); this->Logs(0.3f, 0.58f, 3, {0x9A6B43}); break;
			case 67: this->Tank(0.5f, 0.5f, 0.32f, 0.5f, METAL); break;
			case 68: this->Chimney(0.5f, 0.45f, 1.5f, 0.12f, {0xD8CFC0}); break;
			case 70: case 71:
				for (float a : {0.2f, 0.5f, 0.8f}) for (float b : {0.3f, 0.7f}) this->shapes.Round(a, b, z, z + 0.18f, 0.1f, 0.1f, 10, {0xF6F4EC});
				break;

			case 118: case 119:
				/* Water supply. */
				this->shapes.Round(0.5f, 0.5f, z, z + 0.12f, 0.45f, 0.45f, 16, CONCRETE);
				this->shapes.Round(0.5f, 0.5f, z + 0.12f, z + 0.125f, 0.38f, 0.38f, 16, WATER);
				if (gfx == 119) this->shapes.Box(0.46f, 0.05f, 0.54f, 0.95f, z + 0.16f, z + 0.2f, METAL);
				break;
			case 120:
				/* Water tower. */
				for (float a : {0.3f, 0.7f}) for (float b : {0.3f, 0.7f}) this->shapes.Box(a - 0.03f, b - 0.03f, a + 0.03f, b + 0.03f, z, z + 0.8f, METAL);
				this->shapes.Round(0.5f, 0.5f, z + 0.8f, z + 1.25f, 0.35f, 0.35f, 12, {0x5A9FC0});
				this->shapes.Round(0.5f, 0.5f, z + 1.25f, z + 1.42f, 0.38f, 0.02f, 12, {0xE4E8E7});
				break;

			case 116: this->Plantation(3, 0.6f, {0x4F9A3E}, {0xE8762C}); break;
			case 117: this->Plantation(3, 0.85f, {0x3B7F48}, {0xE9E2CF}); break;

			case 135: case 136:
				/* Batteries that grow. */
				for (float a : {0.25f, 0.75f}) for (float b : {0.25f, 0.75f}) {
					this->shapes.Round(a, b, z, z + 0.3f, 0.12f, 0.12f, 10, {0x2F7DC4});
					this->shapes.Round(a, b, z + 0.3f, z + 0.42f, 0.12f, 0.12f, 10, {0xE8B62C});
					this->shapes.Round(a, b, z + 0.42f, z + 0.47f, 0.04f, 0.04f, 6, METAL);
				}
				break;
			case 137:
				this->shapes.Round(0.5f, 0.5f, z, z + 0.4f, 0.25f, 0.25f, 12, {0xC0302F});
				this->shapes.Round(0.5f, 0.5f, z + 0.4f, z + 0.6f, 0.25f, 0.08f, 12, {0xC0302F});
				this->shapes.Round(0.5f, 0.5f, z + 0.6f, z + 0.72f, 0.09f, 0.09f, 8, {0xF1EEE4});
				break;

			case 148: case 149: case 150: case 151: case 152: case 153: case 154: case 155: {
				static constexpr std::array<Colour3D, 3> plastic{0xE8453A, 0x3E9BE0, 0xF2C530};
				Colour3D c = plastic[(gfx - 148) / 3 % 3];
				this->shapes.Round(0.5f, 0.5f, z, z + 0.15f, 0.42f, 0.42f, 14, {0xF1EEE4});
				this->shapes.Round(0.5f, 0.5f, z + 0.15f, z + 0.8f, 0.1f, 0.05f, 8, c);
				this->shapes.Round(0.5f, 0.5f, z + 0.8f, z + 0.95f, 0.26f, 0.04f, 10, c.Shaded(1.1f));
				break;
			}

			default:
				if (gfx >= 72 && gfx <= 88) {
					this->OpenPit({0xB08D5B}, {0xE8B93A});
				} else if (gfx >= 91 && gfx <= 99) {
					this->OpenPit({0x9A8468}, {0xBFE6F0});
				} else if (gfx >= 100 && gfx <= 115) {
					this->OpenPit({0xA0694B}, {0x8E4A34});
				} else if (gfx >= 164 && gfx <= 166) {
					this->Heap(0.4f, 0.45f, 0.36f, {0xC98B3C});
					this->Heap(0.75f, 0.72f, 0.2f, {0xE0A860});
				} else if (gfx >= 167 && gfx <= 174) {
					if (gfx % 2 == 1) this->Heap(0.5f, 0.5f, 0.4f, {0xF8F6F2}); else this->Hall(0.1f, 0.15f, 0.9f, 0.85f, 0.35f, {0xF7C6DA}, {0xD85A8A});
				} else {
					/* The other industries of toyland: halls in bright colours. */
					static constexpr std::array<Colour3D, 4> walls{0xF7D9A0, 0xF5B7CC, 0xBFE3E8, 0xD9CCF0};
					static constexpr std::array<Colour3D, 4> roofs{0xE8453A, 0x3E9BE0, 0x58B368, 0xF0A030};
					uint32_t h = Hash(gfx);
					if (gfx % 2 == 0) this->SawtoothHall(0.42f, walls[h % 4], roofs[h / 8 % 4]); else this->Hall(0.05f, 0.1f, 0.95f, 0.9f, 0.42f, walls[h % 4], roofs[h / 8 % 4]);
				}
				break;
		}
	}

	void BuildIndustry()
	{
		const Industry *i = Industry::GetByTile(tile);
		if (IsTileOnWater(tile)) {
			this->Sea(surface.Low());
			this->shapes.material = Material3D::Building;
			for (float px : {0.1f, 0.9f}) for (float py : {0.1f, 0.9f}) this->shapes.Box(px - 0.03f, py - 0.03f, px + 0.03f, py + 0.03f, surface.Low(), surface.Low() + 0.3f, {0xD9A441});
			this->BuildRig();
			return;
		}

		IndustryGfx gfx = GetIndustryGfx(tile);
		bool plants = gfx == 16 || gfx == 17 || gfx == 129 || gfx == 130 || gfx == 116 || gfx == 117;
		if (plants) {
			this->Ground(IsSnowAt(tile) ? SNOW.Shaded(0.94f) : gfx <= 17 ? Colour3D{0x47602F} : GrassColour(x, y).Shaded(0.88f));
		} else {
			this->Ground(Colour3D{0xB7AE9C}.Mix(GrassColour(x, y), 0.2f).Shaded(0.96f + 0.06f * Random01(x, y)));
		}
		if (gfx >= NEW_INDUSTRYTILEOFFSET) {
			/* From an add-on; its graphics tell the size and colour. */
			this->BuildCaptured(FromPalette(GetIndustrySpec(i->type)->map_colour), 0.12f);
			return;
		}

		this->shapes.material = Material3D::Building;
		if (IsIndustryCompleted(tile) || plants) {
			this->IndustryModel(gfx);
		} else {
			/* Under construction. */
			float z = surface.Low(), h = 0.12f + 0.12f * GetIndustryConstructionStage(tile);
			this->shapes.Box(0.12f, 0.12f, 0.88f, 0.88f, z, z + h, {0xB99B72}, {0x8C7350});
			if (this->detailed) for (float px : {0.1f, 0.9f}) for (float py : {0.1f, 0.9f}) this->shapes.Box(px - 0.012f, py - 0.012f, px + 0.012f, py + 0.012f, z, z + h + 0.2f, {0xD9A441});
		}
		this->shapes.material = Material3D::Land;
	}

	/** Part of an oil rig: a deck on legs, with something else on it on each tile. */
	void BuildRig()
	{
		float z = surface.Low();
		this->shapes.material = Material3D::Building;
		for (float px : {0.1f, 0.9f}) for (float py : {0.1f, 0.9f}) this->shapes.Box(px - 0.035f, py - 0.035f, px + 0.035f, py + 0.035f, z, z + 0.42f, {0xD9A441});
		z += 0.42f;
		this->shapes.Box(0, 0, 1, 1, z, z + 0.08f, {0xE0B04A}, {0x8E989B});
		z += 0.08f;
		if ((x + y) % 2 == 0) {
			/* Derrick. */
			this->shapes.Round(0.5f, 0.5f, z, z + 1.5f, 0.3f, 0.06f, 4, {0xC0432F}, 0.7853982f);
			this->shapes.Box(0.42f, 0.42f, 0.58f, 0.58f, z + 1.5f, z + 1.58f, {0xF1EEE4});
		} else if (x % 2 == 0) {
			/* Where the workers live. */
			this->shapes.Box(0.12f, 0.15f, 0.88f, 0.6f, z, z + 0.5f, {0xF1EEE4}, {0xC9C4B6});
			this->Windows({0.12f, 0.15f, 0.88f, 0.6f, z, 0.5f, {0xF1EEE4}}, 0.24f);
			this->shapes.Box(0.55f, 0.65f, 0.95f, 0.95f, z, z + 0.06f, {0x4F7F52});
		} else {
			this->shapes.Round(0.3f, 0.3f, z, z + 0.36f, 0.17f, 0.17f, 8, {0xDCE1E1});
			this->shapes.Round(0.7f, 0.65f, z, z + 0.36f, 0.17f, 0.17f, 8, {0xDCE1E1});
			this->shapes.Box(0.7f, 0.1f, 0.78f, 0.18f, z, z + 0.95f, {0x9AA3A5});
		}
		this->shapes.material = Material3D::Land;
	}

	void BuildObject()
	{
		if (IsTileOnWater(tile)) {
			this->Sea(surface.Low());
		} else {
			this->Ground(IsObjectType(tile, OBJECT_OWNED_LAND) ? GrassColour(x, y).Mix(OwnerColour(GetTileOwner(tile)), 0.35f) : GrassColour(x, y));
		}
		this->BuildCaptured(OwnerColour(GetTileOwner(tile)));
	}

	/* -- Stations -- */

	void BuildRailStation()
	{
		Axis axis = GetRailStationAxis(tile);
		Colour3D company = OwnerColour(GetTileOwner(tile));
		this->Ground(BALLAST.Mix(GrassColour(x, y), IsRailWaypoint(tile) ? 0.6f : 0.0f));
		this->BuildTrack(GetRailStationTrack(tile), GetRailType(tile));
		float z = surface.Low();
		this->shapes.material = Material3D::Building;
		/* Give the coordinates along and across the track. */
		auto box = [&](float a0, float c0, float a1, float c1, float z0, float z1, Colour3D side, Colour3D top) {
			if (axis == Axis::X) this->shapes.Box(a0, c0, a1, c1, z + z0, z + z1, side, top); else this->shapes.Box(c0, a0, c1, a1, z + z0, z + z1, side, top);
		};
		if (IsRailWaypoint(tile)) {
			box(0.3f, 0.02f, 0.7f, 0.2f, 0, 0.32f, {0xF1EEE4}, company);
			this->shapes.material = Material3D::Land;
			return;
		}
		this->shapes.material = Material3D::Track;
		box(0, 0, 1, 0.2f, 0, 0.09f, CONCRETE, {0xDCD8CC});
		box(0, 0.8f, 1, 1, 0, 0.09f, CONCRETE, {0xDCD8CC});
		if (this->detailed) {
			box(0, 0.175f, 1, 0.2f, 0.088f, 0.093f, {0xF5E9A8}, {0xF5E9A8});
			box(0, 0.8f, 1, 0.825f, 0.088f, 0.093f, {0xF5E9A8}, {0xF5E9A8});
		}
		this->shapes.material = Material3D::Building;
		StationGfx gfx = GetStationGfx(tile) & ~1;
		if (gfx >= 4) {
			/* Platform with a roof. */
			for (float c : {0.08f, 0.92f}) {
				if (this->detailed) for (float a : {0.2f, 0.8f}) box(a - 0.015f, c - 0.015f, a + 0.015f, c + 0.015f, 0.09f, 0.5f, DARK, DARK);
				box(0, c < 0.5f ? 0.0f : 0.78f, 1, c < 0.5f ? 0.22f : 1.0f, 0.5f, 0.54f, company.Shaded(0.85f), company);
			}
		} else if (gfx == 2) {
			box(0.12f, 0.0f, 0.88f, 0.15f, 0.09f, 0.42f, {0xEBD9B8}, company);
			box(0.08f, 0.0f, 0.92f, 0.19f, 0.42f, 0.47f, company, company);
		} else if (this->detailed) {
			for (float a : {0.25f, 0.75f}) {
				box(a - 0.07f, 0.03f, a + 0.07f, 0.09f, 0.09f, 0.14f, {0x8A6A48}, {0x8A6A48});
				box(a - 0.01f, 0.92f, a + 0.01f, 0.94f, 0.09f, 0.42f, {0x59656A}, {0x59656A});
			}
		}
		this->shapes.material = Material3D::Land;
	}

	/** A low fence along one side of the tile. */
	void Fence(DiagDirection side)
	{
		if (!this->detailed) return;
		float z = surface.Low();
		static constexpr Colour3D RAIL{0xDDE2E3};
		bool along_x = DiagDirToAxis(side) == Axis::Y;
		float at = side == DiagDirection::NE || side == DiagDirection::NW ? 0.02f : 0.98f;
		if (along_x) this->shapes.Box(0, at - 0.008f, 1, at + 0.008f, z + 0.07f, z + 0.09f, RAIL); else this->shapes.Box(at - 0.008f, 0, at + 0.008f, 1, z + 0.07f, z + 0.09f, RAIL);
		for (float a : {0.05f, 0.35f, 0.65f, 0.95f}) {
			float px = along_x ? a : at, py = along_x ? at : a;
			this->shapes.Box(px - 0.01f, py - 0.01f, px + 0.01f, py + 0.01f, z, z + 0.1f, RAIL);
		}
	}

	/** Runway along the X axis. */
	void Runway(float y0, float y1, bool end, bool far_end)
	{
		static constexpr Colour3D PAINT{0xF1F4F4};
		this->Patch(0, y0, 1, y1, 0.006f, {0x4A5054}, surface);
		if (!this->detailed) return;
		for (float py : {y0 + 0.04f, y1 - 0.06f}) this->Patch(0, py, 1, py + 0.02f, 0.012f, PAINT, surface);
		if (end) {
			/* The stripes where planes touch down. */
			float x0 = far_end ? 0.12f : 0.6f;
			for (int i = 0; i < 6; i++) {
				float py = y0 + 0.1f + (y1 - y0 - 0.24f) * i / 5;
				this->Patch(x0, py, x0 + 0.28f, py + 0.045f, 0.012f, PAINT, surface);
			}
		} else {
			float m = (y0 + y1) / 2;
			for (float px : {0.1f, 0.6f}) this->Patch(px, m - 0.015f, px + 0.3f, m + 0.015f, 0.012f, PAINT, surface);
		}
		this->shapes.material = Material3D::Light;
		for (float px : {0.25f, 0.75f}) for (float py : {y0 + 0.01f, y1 - 0.01f}) this->shapes.Box(px - 0.012f, py - 0.012f, px + 0.012f, py + 0.012f, surface.Low(), surface.Low() + 0.03f, {0xFFE9A8});
		this->shapes.material = Material3D::Building;
	}

	/** Terminal with a glass front. */
	void Terminal(float height, Colour3D company)
	{
		float z = surface.Low();
		this->shapes.Box(0.06f, 0, 0.94f, 1, z, z + height, {0xEEF1F0});
		this->shapes.Box(0.05f, 0, 0.95f, 1, z + height * 0.3f, z + height * 0.75f, GLASS);
		this->shapes.Box(0.02f, 0, 0.98f, 1, z + height, z + height + 0.05f, company, {0xD9DFE0});
		if (this->detailed) this->shapes.Box(0.35f, 0.3f, 0.65f, 0.6f, z + height + 0.05f, z + height + 0.13f, {0x9AA3A5});
	}

	/** Hangar for planes, open to the south-east. */
	void Hangar(Colour3D company)
	{
		float z = surface.Low();
		static constexpr int STEPS = 8;
		static constexpr float Y0 = 0.05f, Y1 = 0.85f, WALL = 0.2f, ARCH = 0.34f;
		float last_x = 0.04f, last_z = z + WALL;
		this->shapes.Box(0.04f, Y0, 0.96f, Y1, z, z + WALL, {0xD9DFE0});
		for (int i = 1; i <= STEPS; i++) {
			float a = 3.1415927f * i / STEPS;
			float nx = 0.5f - 0.46f * std::cos(a), nz = z + WALL + ARCH * std::sin(a);
			this->shapes.Flat({last_x, Y0, last_z}, {last_x, Y1, last_z}, {nx, Y1, nz}, {nx, Y0, nz}, company.Mix({0xDDE2E3}, 0.35f));
			for (float py : {Y0, Y1}) this->shapes.Triangle({last_x, py, last_z}, {nx, py, nz}, {0.5f, py, z + WALL}, {0xC8D0D2}, {0.5f, 0.45f, z});
			last_x = nx;
			last_z = nz;
		}
		this->shapes.Quad({0.14f, Y1 + 0.006f, z}, {0.86f, Y1 + 0.006f, z}, {0.86f, Y1 + 0.006f, z + 0.32f}, {0.14f, Y1 + 0.006f, z + 0.32f}, DARK, {0, 1, 0});
	}

	/** Control tower. */
	void ControlTower(Colour3D company)
	{
		float z = surface.Low();
		int sides = this->detailed ? 12 : 6;
		this->shapes.Box(0.2f, 0.2f, 0.8f, 0.8f, z, z + 0.22f, {0xE4E8E7});
		this->shapes.Round(0.5f, 0.5f, z, z + 1.05f, 0.14f, 0.1f, sides, {0xF1EEE4});
		this->shapes.Round(0.5f, 0.5f, z + 1.05f, z + 1.12f, 0.12f, 0.22f, sides, {0xD9DFE0});
		this->shapes.Round(0.5f, 0.5f, z + 1.12f, z + 1.28f, 0.2f, 0.24f, sides, GLASS);
		this->shapes.Round(0.5f, 0.5f, z + 1.28f, z + 1.34f, 0.26f, 0.2f, sides, company);
		if (this->detailed) this->shapes.Box(0.492f, 0.492f, 0.508f, 0.508f, z + 1.34f, z + 1.6f, {0xC0432F});
	}

	/** Dish that looks for planes. */
	void Radar()
	{
		float z = surface.Low();
		this->shapes.Box(0.35f, 0.35f, 0.65f, 0.65f, z, z + 0.15f, {0xD9DFE0});
		this->shapes.Round(0.5f, 0.5f, z + 0.15f, z + 0.5f, 0.05f, 0.04f, 6, {0x9AA3A5});
		this->shapes.Box(0.2f, 0.47f, 0.8f, 0.53f, z + 0.5f, z + 0.72f, {0xE0482F});
	}

	/** One tile of an airport. */
	void BuildAirport(Colour3D company)
	{
		static constexpr Colour3D APRON{0xA3A9A9};
		static constexpr Colour3D YELLOW{0xE8B62C};
		StationGfx gfx = GetAirportGfx(tile);
		if (gfx >= NEW_AIRPORTTILE_OFFSET) {
			this->Ground(APRON);
			this->BuildCaptured(company, 0, 0.55f);
			return;
		}

		bool grass = (gfx >= APT_RADAR_GRASS_FENCE_SW && gfx <= APT_SMALL_DEPOT_SE) || gfx == APT_GRASS_FENCE_NE_FLAG_2;
		if (grass) this->Ground(); else this->Ground(APRON.Shaded(0.985f + 0.03f * Random01(x, y)));
		this->shapes.material = Material3D::Building;
		float z = surface.Low();

		switch (gfx) {
			case APT_APRON_FENCE_NW: case APT_RUNWAY_END_FENCE_NW: case APT_RUNWAY_FENCE_NW: case APT_HELIPAD_2_FENCE_NW:
			case APT_HELIPAD_3_FENCE_NW: case APT_LOW_BUILDING_FENCE_NW: case APT_RUNWAY_END_FENCE_NE_NW: case APT_RUNWAY_END_FENCE_NW_SW: case APT_HELIPAD_3_FENCE_NW_SW:
				this->Fence(DiagDirection::NW);
				break;
			case APT_RUNWAY_END_FENCE_SE: case APT_APRON_FENCE_SE: case APT_RUNWAY_END_FENCE_SE_SW: case APT_APRON_FENCE_SE_SW: case APT_HELIPAD_3_FENCE_SE_SW:
			case APT_RUNWAY_END_FENCE_NE_SE: case APT_HELIPAD_2_FENCE_NE_SE: case APT_APRON_FENCE_NE_SE:
				this->Fence(DiagDirection::SE);
				break;
			default: break;
		}
		switch (gfx) {
			case APT_APRON_FENCE_NE: case APT_EMPTY_FENCE_NE: case APT_RADIO_TOWER_FENCE_NE: case APT_GRASS_FENCE_NE_FLAG: case APT_GRASS_FENCE_NE_FLAG_2: case APT_RADAR_FENCE_NE:
			case APT_APRON_FENCE_NE_SW: case APT_RUNWAY_END_FENCE_NE_NW: case APT_RUNWAY_END_FENCE_NE_SE: case APT_HELIPAD_2_FENCE_NE_SE: case APT_APRON_FENCE_NE_SE:
				this->Fence(DiagDirection::NE);
				break;
			default: break;
		}
		switch (gfx) {
			case APT_APRON_FENCE_SW: case APT_APRON_N_FENCE_SW: case APT_TOWER_FENCE_SW: case APT_RADAR_GRASS_FENCE_SW: case APT_GRASS_FENCE_SW: case APT_RADAR_FENCE_SW:
			case APT_APRON_FENCE_NE_SW: case APT_RUNWAY_END_FENCE_NW_SW: case APT_RUNWAY_END_FENCE_SE_SW: case APT_APRON_FENCE_SE_SW: case APT_HELIPAD_3_FENCE_SE_SW: case APT_HELIPAD_3_FENCE_NW_SW:
				this->Fence(DiagDirection::SW);
				break;
			default: break;
		}

		/* The runway starts at the edge of the airport, or just next to a runway that crosses. */
		bool far_end = x == 0 || !IsTileType(TileXY(x - 1, y), TileType::Station) || GetStationIndex(TileXY(x - 1, y)) != GetStationIndex(tile);
		switch (gfx) {
			case APT_RUNWAY_1: case APT_RUNWAY_2: case APT_RUNWAY_3: case APT_RUNWAY_4: case APT_RUNWAY_5: case APT_RUNWAY_FENCE_NW:
				this->Runway(0.08f, 0.92f, false, false);
				break;

			case APT_RUNWAY_END: case APT_RUNWAY_END_FENCE_SE: case APT_RUNWAY_END_FENCE_NW: case APT_RUNWAY_END_FENCE_NW_SW:
			case APT_RUNWAY_END_FENCE_SE_SW: case APT_RUNWAY_END_FENCE_NE_NW: case APT_RUNWAY_END_FENCE_NE_SE:
				this->Runway(0.08f, 0.92f, true, far_end);
				break;

			case APT_RUNWAY_SMALL_MIDDLE: this->Runway(0.2f, 0.8f, false, false); break;
			case APT_RUNWAY_SMALL_FAR_END: this->Runway(0.2f, 0.8f, true, true); break;
			case APT_RUNWAY_SMALL_NEAR_END: this->Runway(0.2f, 0.8f, true, false); break;

			case APT_STAND: case APT_STAND_1: case APT_STAND_PIER_NE:
				/* Where planes stop for passengers. */
				this->Patch(0.1f, 0.48f, 0.9f, 0.52f, 0.008f, YELLOW, surface);
				this->Patch(0.48f, 0.3f, 0.52f, 0.7f, 0.008f, YELLOW, surface);
				if (gfx == APT_STAND_PIER_NE) this->shapes.Box(0, 0, 0.14f, 1, z + 0.14f, z + 0.3f, GLASS, {0xEEF1F0});
				break;

			case APT_PIER: this->shapes.Box(0.3f, 0, 0.7f, 1, z + 0.1f, z + 0.32f, GLASS, {0xEEF1F0}); break;
			case APT_PIER_NW_NE:
				this->shapes.Box(0.3f, 0, 0.7f, 0.7f, z + 0.1f, z + 0.32f, GLASS, {0xEEF1F0});
				this->shapes.Box(0, 0.3f, 0.3f, 0.7f, z + 0.1f, z + 0.32f, GLASS, {0xEEF1F0});
				break;

			case APT_BUILDING_1: case APT_BUILDING_2: this->Terminal(0.55f, company); break;
			case APT_BUILDING_3: this->Terminal(0.75f, company); break;
			case APT_LOW_BUILDING: case APT_LOW_BUILDING_FENCE_N: case APT_LOW_BUILDING_FENCE_NW: this->Terminal(0.32f, company); break;

			case APT_ROUND_TERMINAL: {
				int sides = this->detailed ? 16 : 8;
				this->shapes.Round(0.5f, 0.5f, z, z + 0.15f, 0.45f, 0.45f, sides, {0xEEF1F0});
				this->shapes.Round(0.5f, 0.5f, z + 0.15f, z + 0.42f, 0.44f, 0.46f, sides, GLASS);
				this->shapes.Round(0.5f, 0.5f, z + 0.42f, z + 0.56f, 0.48f, 0.2f, sides, company);
				break;
			}

			case APT_TOWER: case APT_TOWER_FENCE_SW: this->ControlTower(company); break;
			case APT_DEPOT_SE: case APT_SMALL_DEPOT_SE: this->Hangar(company); break;
			case APT_RADAR_GRASS_FENCE_SW: case APT_RADAR_FENCE_SW: case APT_RADAR_FENCE_NE: this->Radar(); break;

			case APT_RADIO_TOWER_FENCE_NE:
				this->shapes.Round(0.5f, 0.5f, z, z + 1.3f, 0.09f, 0.02f, 4, {0xE0482F});
				break;

			case APT_SMALL_BUILDING_1: case APT_SMALL_BUILDING_2: case APT_SMALL_BUILDING_3:
				this->shapes.Box(0.04f, 0.15f, 0.96f, 0.7f, z, z + 0.28f, {0xF1EEE4});
				this->Windows({0.04f, 0.15f, 0.96f, 0.7f, z, 0.28f, {0xF1EEE4}}, 0.24f);
				this->shapes.Gable(0.04f, 0.15f, 0.96f, 0.7f, z + 0.28f, 0.18f, company, {0xF1EEE4});
				if (gfx == APT_SMALL_BUILDING_2) this->shapes.Box(0.36f, 0.3f, 0.64f, 0.56f, z + 0.28f, z + 0.72f, GLASS, company);
				break;

			case APT_GRASS_FENCE_NE_FLAG: case APT_GRASS_FENCE_NE_FLAG_2:
				this->shapes.Box(0.49f, 0.49f, 0.51f, 0.51f, z, z + 0.45f, {0xDDE2E3});
				this->shapes.Box(0.51f, 0.495f, 0.72f, 0.505f, z + 0.32f, z + 0.44f, {0xE8762C});
				break;

			case APT_HELIPORT: case APT_HELIPAD_1: case APT_HELIPAD_2: case APT_HELIPAD_2_FENCE_NW: case APT_HELIPAD_2_FENCE_NE_SE:
			case APT_HELIPAD_3_FENCE_SE_SW: case APT_HELIPAD_3_FENCE_NW_SW: case APT_HELIPAD_3_FENCE_NW: {
				float top = z + 0.01f;
				if (gfx == APT_HELIPORT) {
					/* This one is on a roof; helicopters land that high. */
					top = z + 60.0f / TILE_SIZE;
					this->shapes.Box(0.15f, 0.15f, 0.85f, 0.85f, z, top - 0.08f, {0xEEF1F0});
					this->Windows({0.15f, 0.15f, 0.85f, 0.85f, z, top - z - 0.08f, {0xEEF1F0}}, 0.3f);
					this->shapes.Box(0.05f, 0.05f, 0.95f, 0.95f, top - 0.08f, top, company, {0x6B7478});
				}
				static constexpr Colour3D PAINT{0xF1F4F4};
				this->shapes.Round(0.5f, 0.5f, top, top + 0.006f, 0.4f, 0.4f, 16, YELLOW);
				this->shapes.Round(0.5f, 0.5f, top + 0.006f, top + 0.012f, 0.35f, 0.35f, 16, {0x59656A});
				for (float px : {0.36f, 0.58f}) this->shapes.Box(px, 0.32f, px + 0.06f, 0.68f, top + 0.012f, top + 0.018f, PAINT);
				this->shapes.Box(0.42f, 0.47f, 0.58f, 0.53f, top + 0.012f, top + 0.018f, PAINT);
				break;
			}

			default: break;
		}
		this->shapes.material = Material3D::Land;
	}

	void BuildStation()
	{
		if (HasStationRail(tile)) {
			this->BuildRailStation();
			return;
		}
		Colour3D company = OwnerColour(GetTileOwner(tile));
		if (IsAnyRoadStop(tile)) {
			this->Ground(PAVEMENT);
			RoadBits bits = IsDriveThroughStopTile(tile) ? AxisToRoadBits(GetDriveThroughStopAxis(tile)) : DiagDirToRoadBits(GetBayRoadStopDir(tile));
			this->RoadPieces(bits, false, HasRoadTypeTram(tile), surface);
			this->shapes.material = Material3D::Building;
			float z = surface.Low();
			bool along_x = bits.Any(ROAD_X);
			for (float c : {0.05f, 0.95f}) {
				float c0 = c - 0.05f, c1 = c + 0.05f;
				if (along_x) this->shapes.Box(0.2f, c0, 0.8f, c1, z + 0.3f, z + 0.33f, company); else this->shapes.Box(c0, 0.2f, c1, 0.8f, z + 0.3f, z + 0.33f, company);
				for (float a : {0.25f, 0.75f}) {
					float px = along_x ? a : c, py = along_x ? c : a;
					this->shapes.Box(px - 0.012f, py - 0.012f, px + 0.012f, py + 0.012f, z, z + 0.3f, DARK);
				}
			}
			this->shapes.material = Material3D::Land;
			return;
		}
		if (IsBuoy(tile)) {
			this->Sea(surface.Low());
			this->shapes.Round(0.5f, 0.5f, surface.Low(), surface.Low() + 0.3f, 0.13f, 0.04f, 8, {0xE0482F});
			return;
		}
		if (IsAirport(tile)) {
			this->BuildAirport(company);
			return;
		}
		if (IsDock(tile)) {
			if (surface.IsFlat()) this->Sea(surface.Low()); else this->BuildShore();
			this->shapes.material = Material3D::Building;
			float z = surface.Low();
			bool along_x = surface.IsFlat() ? (GetStationGfx(tile) - GFX_DOCK_BASE_WATER_PART) % 2 == 0 : DiagDirToAxis(GetDockDirection(tile)) == Axis::X;
			float top = z + (surface.IsFlat() ? 0.14f : 0.5f);
			if (along_x) this->shapes.Box(0, 0.25f, 1, 0.75f, z, top, {0xA98660}, {0xC09A70}); else this->shapes.Box(0.25f, 0, 0.75f, 1, z, top, {0xA98660}, {0xC09A70});
			if (!surface.IsFlat()) this->shapes.Box(0.35f, 0.35f, 0.65f, 0.65f, top, top + 0.3f, {0xF1EEE4}, company);
			this->shapes.material = Material3D::Land;
			return;
		}
		if (IsOilRig(tile)) {
			this->Sea(surface.Low());
			this->BuildRig();
			return;
		}
		if (IsTileOnWater(tile)) this->Sea(surface.Low()); else this->Ground(CONCRETE);
		this->BuildCaptured(company);
	}

	/* -- Bridges and tunnels -- */

	/** Piece of bridge from the northern to the southern side of the tile. */
	void BridgeDeck(Axis axis, float z0, float z1, TileIndex end, BridgeType type)
	{
		static constexpr float A = BRIDGE_INSET_3D, B = 1 - A, T = 0.09f;
		static constexpr std::array<Colour3D, 5> colours{0xB0543C, 0x6F7F88, 0xC9C4B6, 0x8C5A3C, 0x5E7F9A};
		Colour3D c = type == 0 ? Colour3D{0x9A7048} : colours[type % colours.size()];
		auto p = [&](float a, float side, float dz) {
			float z = z0 + (z1 - z0) * a + dz;
			return axis == Axis::X ? Vec3{a, side, z} : Vec3{side, a, z};
		};
		Vec3 out = axis == Axis::X ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
		this->shapes.Flat(p(0, A, 0), p(1, A, 0), p(1, B, 0), p(0, B, 0), CONCRETE);
		this->shapes.Quad(p(0, A, -T), p(1, A, -T), p(1, A, 0.09f), p(0, A, 0.09f), c, out * -1);
		this->shapes.Quad(p(0, B, -T), p(1, B, -T), p(1, B, 0.09f), p(0, B, 0.09f), c, out);
		if (this->detailed) {
			this->shapes.Quad(p(0, A, -T), p(1, A, -T), p(1, B, -T), p(0, B, -T), c.Shaded(0.7f), {0, 0, -1});
			if (type >= 3) {
				/* Truss. */
				for (float side : {A, B}) {
					this->shapes.Quad(p(0, side, 0.42f), p(1, side, 0.42f), p(1, side, 0.46f), p(0, side, 0.46f), c, out);
					this->shapes.Quad(p(0, side, 0.09f), p(0.05f, side, 0.09f), p(0.5f, side, 0.44f), p(0.45f, side, 0.44f), c, out);
					this->shapes.Quad(p(0.95f, side, 0.09f), p(1, side, 0.09f), p(0.55f, side, 0.44f), p(0.5f, side, 0.44f), c, out);
				}
			}
		}
		switch (GetTunnelBridgeTransportType(end)) {
			case TransportType::Rail: this->TrackLine(p(0, 0.5f, 0.005f), p(1, 0.5f, 0.005f), GetRailType(end)); break;
			case TransportType::Road: this->shapes.Flat(p(0, 0.23f, 0.015f), p(1, 0.23f, 0.015f), p(1, 0.77f, 0.015f), p(0, 0.77f, 0.015f), ASPHALT); break;
			default:
				this->shapes.material = Material3D::Water;
				this->shapes.Flat(p(0, 0.2f, 0.02f), p(1, 0.2f, 0.02f), p(1, 0.8f, 0.02f), p(0, 0.8f, 0.02f), WATER);
				this->shapes.material = Material3D::Land;
				break;
		}
	}

	void BuildBridgeMiddle()
	{
		TileIndex end = GetSouthernBridgeEnd(tile);
		Axis axis = GetBridgeAxis(tile);
		float z = static_cast<float>(GetBridgePixelHeight(end)) / TILE_SIZE;
		this->BridgeDeck(axis, z, z, end, GetBridgeType(end));
		if ((axis == Axis::X ? x : y) % 2 == 0) {
			float ground = surface.At(0.5f, 0.5f);
			for (float side : {0.16f, 0.84f}) {
				float px = axis == Axis::X ? 0.5f : side, py = axis == Axis::X ? side : 0.5f;
				this->shapes.Box(px - 0.05f, py - 0.05f, px + 0.05f, py + 0.05f, ground - 0.1f, z - 0.08f, STONE);
			}
		}
	}

	void BuildTunnelBridge()
	{
		DiagDirection dir = GetTunnelBridgeDirection(tile);
		Axis axis = DiagDirToAxis(dir);
		if (IsBridge(tile)) {
			this->Ground();
			float z = static_cast<float>(GetBridgePixelHeight(tile)) / TILE_SIZE;
			/* On a slope the bridge is level, otherwise there is a ramp. */
			float low = surface.IsFlat() ? surface.n + 0.012f : z;
			bool to_south = dir == DiagDirection::SW || dir == DiagDirection::SE;
			this->BridgeDeck(axis, to_south ? low : z, to_south ? z : low, tile, GetBridgeType(tile));
			this->shapes.Box(0.08f, 0.08f, 0.92f, 0.92f, surface.Low() - 0.02f, std::max(surface.Low(), low - 0.09f), STONE);
			return;
		}

		/* Tunnel: a cut into the slope up to a wall with the entrance. Coordinates are from the entrance into the hill. */
		float low = surface.Low();
		auto p = [&](float a, float side, float z) {
			switch (dir) {
				case DiagDirection::NE: return Vec3{1 - a, side, z};
				case DiagDirection::SW: return Vec3{a, side, z};
				case DiagDirection::NW: return Vec3{side, 1 - a, z};
				default: return Vec3{side, a, z};
			}
		};
		auto top = [&](float a, float side) { Vec3 q = p(a, side, 0); return p(a, side, surface.At(q.x, q.y)); };
		static constexpr float A = 0.2f, B = 0.8f, E = 0.7f;
		Colour3D ground = GroundColour(tile);
		this->shapes.Flat(top(0, 0), top(1, 0), top(1, A), top(0, A), ground);
		this->shapes.Flat(top(0, B), top(1, B), top(1, 1), top(0, 1), ground);
		this->shapes.Flat(top(E, A), top(1, A), top(1, B), top(E, B), ground);
		this->shapes.Flat(p(0, A, low), p(E, A, low), p(E, B, low), p(0, B, low), BALLAST);
		Vec3 across = p(0, 1, 0) - p(0, 0, 0), in = p(1, 0, 0) - p(0, 0, 0);
		this->shapes.Quad(p(0, A, low), p(E, A, low), top(E, A), top(0, A), STONE, across);
		this->shapes.Quad(p(0, B, low), p(E, B, low), top(E, B), top(0, B), STONE, across * -1);
		this->shapes.Quad(p(E, A, low), p(E, B, low), top(E, B) + Vec3{0, 0, 0.1f}, top(E, A) + Vec3{0, 0, 0.1f}, {0xB5AD9F}, in * -1);
		this->shapes.Quad(p(E - 0.01f, 0.28f, low), p(E - 0.01f, 0.72f, low), p(E - 0.01f, 0.72f, low + 0.33f), p(E - 0.01f, 0.28f, low + 0.33f), {0x15191B}, in * -1);
		if (GetTunnelBridgeTransportType(tile) == TransportType::Rail) {
			this->TrackLine(p(0, 0.5f, low), p(E, 0.5f, low), GetRailType(tile), false);
		} else {
			this->shapes.Flat(p(0, 0.23f, low + 0.015f), p(E, 0.23f, low + 0.015f), p(E, 0.77f, low + 0.015f), p(0, 0.77f, low + 0.015f), ASPHALT);
		}
	}
};

/**
 * Build the model of a piece of the map.
 * @param cx Horizontal number of the piece.
 * @param cy Vertical number of the piece.
 * @param detailed Whether to add things that are only visible from close by.
 * @param[out] mesh The model, relative to the northern corner of the piece.
 * @param[out] lines The highlighted tracks.
 */
void BuildChunk3D(uint cx, uint cy, bool detailed, Mesh3D &mesh, Mesh3D &lines)
{
	mesh.clear();
	lines.clear();
	TileBuilder builder(mesh, lines, cx, cy, detailed);
	for (uint y = cy * CHUNK3D_SIZE; y < (cy + 1) * CHUNK3D_SIZE; y++) {
		for (uint x = cx * CHUNK3D_SIZE; x < (cx + 1) * CHUNK3D_SIZE; x++) {
			if (x > Map::MaxX() || y > Map::MaxY()) continue;
			builder.Build(TileXY(x, y));
		}
	}
}

/* ---- Vehicles ---- */

/** Where a vehicle is shown; it moves there smoothly. */
struct ShownVehicle {
	Vec3 pos;
	float angle;
	uint32_t seen;
};

static std::unordered_map<uint32_t, ShownVehicle> _shown_vehicles;
static uint32_t _vehicle_frame = 0;

/** Angle of a direction; 0 is along the x axis. */
static float DirectionAngle(Direction dir)
{
	/* South-west is along x, south-east along y. */
	return (to_underlying(Direction::SW) - to_underlying(dir)) * 0.7853982f;
}

/** Get where a vehicle is shown. */
Vec3 GetVehiclePosition3D(const Vehicle *v)
{
	if (auto it = _shown_vehicles.find(v->index.base()); it != _shown_vehicles.end()) return it->second.pos;
	return {static_cast<float>(v->x_pos) / TILE_SIZE, static_cast<float>(v->y_pos) / TILE_SIZE, static_cast<float>(v->z_pos) / TILE_SIZE};
}

/** Draws a vehicle; x is forward. */
class VehicleBuilder {
public:
	explicit VehicleBuilder(Mesh3D &mesh) : s(mesh) { s.material = Material3D::Vehicle; }

	Shapes s;
	Colour3D colour, second;

	void Wheels(float l, float w, float z)
	{
		s.Box(-l * 0.8f, -w * 0.7f, l * 0.8f, w * 0.7f, 0.02f, z, DARK);
	}

	void Cargo(const Vehicle *v, float l, float w, float z0, float z1)
	{
		const CargoSpec *cargo = CargoSpec::Get(v->cargo_type);
		float full = v->cargo_cap == 0 ? 0 : static_cast<float>(v->cargo.StoredCount()) / v->cargo_cap;
		if (cargo->classes.Any({CargoClass::Passengers, CargoClass::Mail})) {
			Colour3D body = cargo->classes.Test(CargoClass::Mail) ? colour : Colour3D{0xF6EEDC};
			s.Box(-l, -w, l, w, z0, z1, body, second.Mix(DARK, 0.4f));
			s.Box(-l * 1.004f, -w * 1.02f, l * 1.004f, w * 1.02f, z0, z0 + 0.045f, colour);
			if (cargo->classes.Test(CargoClass::Passengers)) s.Box(-l * 0.92f, -w * 1.02f, l * 0.92f, w * 1.02f, z0 + 0.075f, z0 + 0.14f, DARK.Mix(GLASS, 0.35f));
		} else if (cargo->classes.Test(CargoClass::Liquid)) {
			Colour3D c = colour.Mix({0xD5DDE0}, 0.5f);
			s.Box(-l, -w * 0.75f, l, w * 0.75f, z0, z1 - 0.03f, c);
			s.Box(-l * 0.95f, -w * 0.95f, l * 0.95f, w * 0.95f, z0 + 0.03f, z1 - 0.065f, c);
			s.Box(-0.05f, -0.04f, 0.05f, 0.04f, z1 - 0.03f, z1, DARK);
		} else if (cargo->classes.Any({CargoClass::Express, CargoClass::Armoured, CargoClass::Refrigerated, CargoClass::Covered})) {
			s.Box(-l, -w, l, w, z0, z1, colour.Mix({0xE8DCC6}, 0.4f), colour.Shaded(0.75f));
			s.Box(-0.06f, -w * 1.02f, 0.06f, w * 1.02f, z0 + 0.02f, z1 - 0.03f, colour.Shaded(0.7f));
		} else {
			/* Open wagon with what is in it. */
			float rim = z0 + (z1 - z0) * 0.55f;
			s.Box(-l, -w, l, w, z0, rim, colour.Shaded(0.85f), DARK);
			if (full > 0) {
				Colour3D load = FromPalette(cargo->legend_colour).Mix(DARK, 0.15f);
				float h = rim - 0.02f + full * 0.09f;
				s.Box(-l * 0.9f, -w * 0.85f, l * 0.9f, w * 0.85f, rim - 0.02f, h, load);
				s.Box(-l * 0.6f, -w * 0.5f, l * 0.6f, w * 0.5f, h, h + full * 0.04f, load.Shaded(1.1f));
			}
		}
	}

	void DrawTrain(const Train *v)
	{
		float l = v->gcache.cached_veh_length / 32.0f - 0.022f, w = 0.105f;
		this->Wheels(l, w, 0.085f);
		if (!v->IsEngine() && !v->IsMultiheaded()) {
			this->Cargo(v, l, w, 0.08f, 0.3f);
			return;
		}
		const Engine *e = Engine::Get(v->engine_type);
		if (e->VehInfo<RailVehicleInfo>().engclass == EngineClass::Steam) {
			/* Boiler in front, cab at the back. */
			s.Box(-l * 0.25f, -w * 0.62f, l, w * 0.62f, 0.1f, 0.25f, colour.Shaded(0.9f), colour);
			s.Box(-l, -w, -l * 0.25f, w, 0.09f, 0.34f, colour, DARK);
			s.Box(l * 0.62f, -0.028f, l * 0.8f, 0.028f, 0.24f, 0.36f, DARK);
			s.Box(l * 0.1f, -0.025f, l * 0.25f, 0.025f, 0.24f, 0.3f, {0xD9B44A});
		} else {
			s.Box(-l, -w, l, w, 0.08f, 0.27f, colour, colour.Shaded(0.8f));
			s.Box(-l * 0.72f, -w * 0.88f, l * 0.72f, w * 0.88f, 0.27f, 0.325f, second.Mix(DARK, 0.35f));
			s.Box(l * 0.7f, -w * 0.9f, l * 1.01f, w * 0.9f, 0.19f, 0.25f, DARK);
			s.Box(-l * 1.002f, -w * 1.02f, l * 1.002f, w * 1.02f, 0.125f, 0.15f, {0xF6EEDC});
		}
		s.material = Material3D::Light;
		if (v->IsFrontEngine()) s.Box(l * 0.99f, -w * 0.5f, l * 1.03f, w * 0.5f, 0.1f, 0.125f, {0xFFF2C0});
		s.material = Material3D::Vehicle;
	}

	void DrawRoadVehicle(const RoadVehicle *v)
	{
		float l = v->gcache.cached_veh_length / 32.0f * 0.92f, w = 0.065f;
		this->Wheels(l, w, 0.05f);
		if (CargoSpec::Get(v->cargo_type)->classes.Test(CargoClass::Passengers)) {
			s.Box(-l, -w, l, w, 0.045f, 0.2f, colour, {0xF6EEDC});
			s.Box(-l * 0.93f, -w * 1.03f, l * 1.01f, w * 1.03f, 0.11f, 0.165f, DARK.Mix(GLASS, 0.35f));
			return;
		}
		s.Box(l * 0.55f, -w, l, w, 0.045f, 0.17f, colour);
		s.Box(l * 0.75f, -w * 0.9f, l * 1.02f, w * 0.9f, 0.11f, 0.155f, DARK.Mix(GLASS, 0.35f));
		s.origin.x -= s.cos * l * 0.22f;
		s.origin.y -= s.sin * l * 0.22f;
		this->Cargo(v, l * 0.75f, w, 0.05f, 0.2f);
	}

	void DrawShip(const Ship *v)
	{
		float l = 0.48f, w = 0.13f;
		Colour3D hull = colour.Shaded(0.8f);
		s.Box(-l, -w, l * 0.5f, w, -0.02f, 0.12f, hull, {0xC9A877});
		s.Quad({l * 0.5f, -w, -0.02f}, {l, 0, 0.0f}, {l * 1.05f, 0, 0.14f}, {l * 0.5f, -w, 0.12f}, hull, Vec3{0.3f, -0.9f, 0}.Normalized());
		s.Quad({l * 0.5f, w, -0.02f}, {l, 0, 0.0f}, {l * 1.05f, 0, 0.14f}, {l * 0.5f, w, 0.12f}, hull, Vec3{0.3f, 0.9f, 0}.Normalized());
		s.Flat({l * 0.5f, -w, 0.12f}, {l * 1.05f, 0, 0.14f}, {l * 0.5f, w, 0.12f}, {l * 0.5f, w, 0.12f}, {0xC9A877});
		s.Box(-l * 0.85f, -w * 0.75f, -l * 0.35f, w * 0.75f, 0.12f, 0.3f, {0xF6F2E8});
		s.Box(-l * 0.36f, -w * 0.7f, -l * 0.33f, w * 0.7f, 0.2f, 0.26f, DARK);
		s.Box(-l * 0.7f, -0.035f, -l * 0.52f, 0.035f, 0.3f, 0.42f, colour);
		if (v->cargo.StoredCount() > 0) s.Box(-l * 0.25f, -w * 0.7f, l * 0.42f, w * 0.7f, 0.12f, 0.18f, FromPalette(CargoSpec::Get(v->cargo_type)->legend_colour));
	}

	void DrawAircraft(const Aircraft *v)
	{
		Colour3D white{0xF7F6F1};
		if (v->subtype == AIR_HELICOPTER) {
			s.Box(-0.12f, -0.07f, 0.14f, 0.07f, 0.03f, 0.17f, colour, white);
			s.Box(0.06f, -0.06f, 0.15f, 0.06f, 0.08f, 0.15f, DARK);
			s.Box(-0.34f, -0.02f, -0.12f, 0.02f, 0.11f, 0.15f, colour);
			s.Box(-0.36f, -0.01f, -0.31f, 0.01f, 0.1f, 0.24f, colour);
			float a = _vehicle_frame * 0.9f;
			for (int i = 0; i < 2; i++, a += 1.5707963f) {
				Vec3 d{std::cos(a) * 0.3f, std::sin(a) * 0.3f, 0}, n{-std::sin(a) * 0.015f, std::cos(a) * 0.015f, 0}, up{0, 0, 0.2f};
				s.Flat(d + n + up, d - n + up, d * -1 - n + up, d * -1 + n + up, DARK);
			}
			return;
		}
		float k = AircraftVehInfo(v->engine_type)->subtype & AIR_FAST ? 1.15f : 1.0f;
		float l = 0.4f * k, w = 0.05f;
		s.Box(-l, -w, l * 0.8f, w, 0.05f, 0.15f, white);
		s.Box(-l * 0.98f, -w * 1.03f, l * 0.7f, w * 1.03f, 0.085f, 0.105f, colour);
		s.Box(l * 0.8f, -w * 0.65f, l, w * 0.65f, 0.06f, 0.125f, white, DARK);
		for (float side : {-1.0f, 1.0f}) {
			s.Flat({0.1f, side * w, 0.075f}, {-0.04f, side * w, 0.075f}, {-0.15f, side * l * 0.95f, 0.095f}, {-0.09f, side * l * 0.95f, 0.095f}, {0xDADFE0});
			s.Flat({-l * 0.78f, side * w, 0.13f}, {-l * 0.95f, side * w, 0.13f}, {-l * 1.05f, side * 0.17f, 0.14f}, {-l * 0.98f, side * 0.17f, 0.14f}, {0xDADFE0});
			s.Box(-0.03f, side * 0.17f - 0.02f, 0.07f, side * 0.17f + 0.02f, 0.04f, 0.08f, colour);
		}
		s.Quad({-l * 0.75f, 0.004f, 0.15f}, {-l, 0.004f, 0.15f}, {-l * 1.08f, 0.004f, 0.29f}, {-l * 0.95f, 0.004f, 0.29f}, colour, {0, 1, 0});
		s.Quad({-l * 0.75f, -0.004f, 0.15f}, {-l, -0.004f, 0.15f}, {-l * 1.08f, -0.004f, 0.29f}, {-l * 0.95f, -0.004f, 0.29f}, colour, {0, -1, 0});
	}

	void DrawEffect(const Vehicle *v)
	{
		Colour3D c{0xF4F6F6};
		float size = 0.09f;
		switch (v->subtype) {
			case EV_DIESEL_SMOKE: c = {0x6E7678}; size = 0.05f; break;
			case EV_ELECTRIC_SPARK: c = {0xBFE6FF}; size = 0.03f; s.material = Material3D::Light; break;
			case EV_BREAKDOWN_SMOKE:
			case EV_BREAKDOWN_SMOKE_AIRCRAFT:
			case EV_CRASH_SMOKE: c = {0x4A4F52}; break;
			case EV_EXPLOSION_LARGE:
			case EV_EXPLOSION_SMALL: c = {0xFF9A3D}; size = 0.2f; s.material = Material3D::Light; break;
			case EV_CHIMNEY_SMOKE:
			case EV_COPPER_MINE_SMOKE: size = 0.17f; break;
			case EV_BULLDOZER:
				s.Box(-0.08f, -0.05f, 0.08f, 0.05f, 0.02f, 0.13f, {0xE8B23A});
				return;
			default: break;
		}
		size *= 0.7f + 0.06f * (EffectVehicle::From(v)->animation_state & 7);
		s.Round(0, 0, -size, 0, size * 0.6f, size, 6, c.Shaded(0.92f));
		s.Round(0, 0, 0, size * 0.8f, size, size * 0.35f, 6, c);
		s.material = Material3D::Vehicle;
	}
};

/**
 * Build the models of all vehicles in sight.
 * @param origin What the positions are relative to.
 * @param radius How far vehicles are visible.
 * @param dt Seconds since the last time.
 * @param[out] mesh The vehicles.
 * @param[out] occupied Pieces of highlighted track that trains are on.
 */
void BuildVehicles3D(const Vec3 &origin, float radius, float dt, Mesh3D &mesh, Mesh3D &occupied)
{
	mesh.clear();
	occupied.clear();
	_vehicle_frame++;
	float ease = 1 - std::exp(-dt * 22);
	VehicleBuilder builder(mesh);
	Shapes strip(occupied);
	strip.material = Material3D::Overlay;

	for (const Vehicle *v : Vehicle::Iterate()) {
		if (v->vehstatus.Test(VehState::Hidden) || v->type == VehicleType::Disaster) continue;
		Vec3 pos{static_cast<float>(v->x_pos) / TILE_SIZE, static_cast<float>(v->y_pos) / TILE_SIZE, static_cast<float>(v->z_pos) / TILE_SIZE};
		if (std::abs(pos.x - origin.x) > radius || std::abs(pos.y - origin.y) > radius) continue;
		/* Shadows of aircraft and rotors are vehicles too. */
		if (v->type == VehicleType::Aircraft && !Aircraft::From(v)->IsNormalAircraft()) continue;

		float angle = v->type == VehicleType::Effect ? 0 : DirectionAngle(v->direction);
		auto [it, added] = _shown_vehicles.try_emplace(v->index.base(), ShownVehicle{pos, angle, _vehicle_frame});
		ShownVehicle &shown = it->second;
		Vec3 d = pos - shown.pos;
		if (shown.seen + 1 < _vehicle_frame || d.Dot(d) > 1) {
			shown.pos = pos;
			shown.angle = angle;
		} else {
			shown.pos = shown.pos + d * ease;
			shown.angle += std::remainder(angle - shown.angle, 6.2831853f) * ease * 0.7f;
		}
		shown.seen = _vehicle_frame;

		Shapes &s = builder.s;
		s.origin = shown.pos - origin;
		s.base = s.origin.z;
		s.Rotate(shown.angle);
		s.pitch = 0;
		if (v->type == VehicleType::Aircraft) {
			int x = Clamp<int>(v->x_pos, 0, Map::MaxX() * TILE_SIZE - 1), y = Clamp<int>(v->y_pos, 0, Map::MaxY() * TILE_SIZE - 1);
			s.base = static_cast<float>(GetSlopePixelZ(x, y)) / TILE_SIZE - origin.z;
		}
		if (v->type == VehicleType::Effect) {
			builder.DrawEffect(v);
			continue;
		}

		if (v->type == VehicleType::Train || v->type == VehicleType::Road) {
			/* The slope along the direction of travel. */
			float reach = 3;
			int fx = static_cast<int>(v->x_pos + std::cos(angle) * reach), fy = static_cast<int>(v->y_pos + std::sin(angle) * reach);
			int bx = static_cast<int>(v->x_pos - std::cos(angle) * reach), by = static_cast<int>(v->y_pos - std::sin(angle) * reach);
			TileIndex tile = TileVirtXY(v->x_pos, v->y_pos);
			/* Vehicles on a span follow its level deck, not the terrain
			 * underneath. Bridge ramps use the ground vehicle slope. */
			if (IsValidTile(tile) && !IsTunnelTile(tile) && (!IsBridgeAbove(tile) || v->tile == tile) &&
					TileVirtXY(fx, fy) == tile && TileVirtXY(bx, by) == tile) {
				int rise = GetSlopePixelZ(fx, fy, true) - GetSlopePixelZ(bx, by, true);
				s.pitch = Clamp(rise / (2 * reach), -0.5f, 0.5f);
			}
		}

		const Livery *livery = Company::IsValidID(v->owner) ? GetEngineLivery(v->engine_type, v->owner, EngineID::Invalid(), v, LIT_ALL) : nullptr;
		builder.colour = livery == nullptr ? Colour3D{0x8A9499} : CompanyColour(livery->colour1);
		builder.second = livery == nullptr ? DARK : CompanyColour(livery->colour2);
		if (v->vehstatus.Test(VehState::Crashed)) builder.colour = builder.second = {0x4A4F52};
		switch (v->type) {
			case VehicleType::Train: {
				const Train *t = Train::From(v);
				builder.DrawTrain(t);
				strip.origin = shown.pos - origin;
				strip.Rotate(shown.angle);
				strip.pitch = s.pitch;
				float l = t->gcache.cached_veh_length / 32.0f + 0.03f;
				strip.Flat({-l, -0.2f, 0.065f}, {l, -0.2f, 0.065f}, {l, 0.2f, 0.065f}, {-l, 0.2f, 0.065f}, {0xF0512D});
				break;
			}
			case VehicleType::Road: builder.DrawRoadVehicle(RoadVehicle::From(v)); break;
			case VehicleType::Ship: builder.DrawShip(Ship::From(v)); break;
			case VehicleType::Aircraft: builder.DrawAircraft(Aircraft::From(v)); break;
			default: break;
		}
	}

	if (_vehicle_frame % 256 == 0) {
		std::erase_if(_shown_vehicles, [](const auto &i) { return i.second.seen + 64 < _vehicle_frame; });
	}
}

/* ---- Selections ---- */

/**
 * Build what marks tiles, like where something is going to be built.
 * @param origin What the positions are relative to.
 * @param radius How far to look, in tiles.
 * @param[out] mesh The marks.
 */
void BuildSelection3D(const Vec3 &origin, int radius, Mesh3D &mesh)
{
	mesh.clear();
	bool everywhere;
	if (!HasTileMarks3D(everywhere)) return;

	int x0 = static_cast<int>(origin.x) - radius, y0 = static_cast<int>(origin.y) - radius;
	int x1 = static_cast<int>(origin.x) + radius, y1 = static_cast<int>(origin.y) + radius;
	if (!everywhere) {
		int ox = std::min(0, _thd.offs.x), oy = std::min(0, _thd.offs.y);
		if (!_thd.diagonal) {
			x0 = std::max(x0, (_thd.pos.x + ox) / static_cast<int>(TILE_SIZE) - 1);
			y0 = std::max(y0, (_thd.pos.y + oy) / static_cast<int>(TILE_SIZE) - 1);
			x1 = std::min(x1, (_thd.pos.x + ox + _thd.size.x + _thd.outersize.x) / static_cast<int>(TILE_SIZE) + 1);
			y1 = std::min(y1, (_thd.pos.y + oy + _thd.size.y + _thd.outersize.y) / static_cast<int>(TILE_SIZE) + 1);
		}
	}
	x0 = std::max(x0, 0);
	y0 = std::max(y0, 0);
	x1 = std::min<int>(x1, Map::MaxX() - 1);
	y1 = std::min<int>(y1, Map::MaxY() - 1);

	Shapes s(mesh);
	s.material = Material3D::Overlay;
	for (int y = y0; y <= y1; y++) {
		for (int x = x0; x <= x1; x++) {
			TileIndex tile = TileXY(x, y);
			HighLightStyle rail{};
			TileMark3D mark = GetTileMark3D(tile, rail);
			if (mark == TileMark3D::None) continue;

			Surface f = GetSurface(tile);
			s.origin = Vec3{static_cast<float>(x), static_cast<float>(y), 0} - origin;
			s.base = s.origin.z;
			if (mark == TileMark3D::Point) {
				s.Round(0, 0, f.n, f.n + 0.5f, 0.02f, 0.14f, 8, Colour3D{0xF0512D, 235});
				continue;
			}
			if (mark == TileMark3D::Rail || mark == TileMark3D::RailRed) {
				static constexpr std::array<std::array<float, 4>, 6> ends{{{0, 0.5f, 1, 0.5f}, {0.5f, 0, 0.5f, 1}, {0, 0.5f, 0.5f, 0}, {1, 0.5f, 0.5f, 1}, {0.5f, 0, 1, 0.5f}, {0, 0.5f, 0.5f, 1}}};
				auto &e = ends[rail];
				Vec3 a{e[0], e[1], f.At(e[0], e[1])}, b{e[2], e[3], f.At(e[2], e[3])};
				Vec3 d = b - a;
				float l = std::sqrt(d.x * d.x + d.y * d.y);
				Vec3 side = Vec3{-d.y / l, d.x / l, 0} * 0.2f, up{0, 0, 0.08f};
				s.Flat(a - side + up, b - side + up, b + side + up, a + side + up, mark == TileMark3D::Rail ? Colour3D{0x11B58F, 235} : Colour3D{0xE2362A, 235});
				continue;
			}
			Colour3D c = mark == TileMark3D::White ? Colour3D{0xFFFFFF, 150} : mark == TileMark3D::Blue ? Colour3D{0x2E8BE6, 80} : Colour3D{0xE2362A, 150};
			static constexpr float I = 0.03f, Z = 0.07f;
			auto p = [&](float px, float py) { return Vec3{px, py, f.At(px, py) + Z}; };
			if (f.FoldNS()) {
				s.Flat(p(I, I), p(1 - I, I), p(1 - I, 1 - I), p(1 - I, 1 - I), c);
				s.Flat(p(I, I), p(1 - I, 1 - I), p(I, 1 - I), p(I, 1 - I), c);
			} else {
				s.Flat(p(I, I), p(1 - I, I), p(I, 1 - I), p(I, 1 - I), c);
				s.Flat(p(1 - I, I), p(1 - I, 1 - I), p(I, 1 - I), p(I, 1 - I), c);
			}
		}
	}

	/* Pins stand upright, and are as large on the screen from far away as from close by. */
	float size = std::max(1.0f, _view3d.camera.distance / 24);
	for (TileIndex tile : GetPlannedPins()) {
		int x = TileX(tile), y = TileY(tile);
		if (!IsInsideMM(x, x0, x1 + 1) || !IsInsideMM(y, y0, y1 + 1)) continue;
		s.origin = Vec3{static_cast<float>(x), static_cast<float>(y), 0} - origin;
		s.base = s.origin.z;
		float z = GetSurface(tile).At(0.5f, 0.5f);
		static constexpr Colour3D PIN{0xF0512D, 255};
		s.Round(0.5f, 0.5f, z, z + 0.9f * size, 0.02f * size, 0.09f * size, 8, PIN);
		s.Round(0.5f, 0.5f, z + 0.8f * size, z + 1.0f * size, 0.16f * size, 0.3f * size, 12, PIN);
		s.Round(0.5f, 0.5f, z + 1.0f * size, z + 1.25f * size, 0.3f * size, 0.12f * size, 12, PIN);
	}
}

/**
 * Let the sea continue outside of the map.
 * @param origin What the positions are relative to.
 * @param[out] mesh The sea.
 */
void BuildSurroundings3D(const Vec3 &origin, Mesh3D &mesh)
{
	static constexpr float REACH = 250; ///< As far as positions can be stored.
	mesh.clear();
	Shapes s(mesh);
	s.material = Material3D::Water;
	float x0 = Clamp(1 - origin.x, -REACH, REACH), y0 = Clamp(1 - origin.y, -REACH, REACH), z = 0.04f - origin.z;
	if (!_settings_game.construction.freeform_edges) x0 = Clamp(-origin.x, -REACH, REACH), y0 = Clamp(-origin.y, -REACH, REACH);
	float x1 = Clamp(Map::MaxX() - origin.x, -REACH, REACH), y1 = Clamp(Map::MaxY() - origin.y, -REACH, REACH);
	auto sea = [&](float ax, float ay, float bx, float by) {
		if (ax < bx && ay < by) s.Flat({ax, ay, z}, {bx, ay, z}, {bx, by, z}, {ax, by, z}, WATER);
	};
	sea(-REACH, -REACH, REACH, y0);
	sea(-REACH, y1, REACH, REACH);
	sea(-REACH, y0, x0, y1);
	sea(x1, y0, REACH, y1);
}

/** Forget everything that depends on the game or the graphics that were loaded. */
void ResetMeshes3D()
{
	_shown_vehicles.clear();
	_sprite_looks.clear();
}
