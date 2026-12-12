#include "stdafx.h"
#include "Terrain3D.h"
#include "RandomLevelMap.h"
#include <algorithm>
#include <cmath>

float Terrain3D::Height(float x, float z)
{
    // Small continuous slopes preserve the existing connected navigation grid.
    return std::sin(x * .085f) * .30f + std::cos(z * .071f) * .24f;
}

void Terrain3D::Reset(const std::shared_ptr<SurfaceSet3D>& nextSurfaces, bool useContaminatedSoil)
{
    chunks.clear();
    surfaces = nextSurfaces;
    if (surfaces)
    {
        stoneLayer = surfaces->Find("SootStone");
        soilLayer = surfaces->Find("GraveSoil");
        contaminationLayer = useContaminatedSoil ? surfaces->Find("ContaminatedSoil") : soilLayer;
    }
}

std::shared_ptr<Geometry3D> Terrain3D::BuildChunk(const RandomLevelMap& map, int cx, int cz) const
{
    PROFILE_SCOPE(CacheBuild);
    auto mesh = std::make_shared<Geometry3D>();
    mesh->surfaces = surfaces;
    const int endX = std::min(cx + ChunkSize, map.Width);
    const int endZ = std::min(cz + ChunkSize, map.Height);
    mesh->minimum = {float(cx), -.65f, float(cz)};
    mesh->maximum = {float(endX), 1.f, float(endZ)};
    mesh->vertices.reserve(6 * (endX - cx) * (endZ - cz));

    for (int z = cz; z < endZ; ++z)
    {
        for (int x = cx; x < endX; ++x)
        {
            const int tile = map.Tile(x, z);
            const bool water = tile == 2;
            const auto& region = map.DistrictAt(x, z);
            Color c = water ? region.water : region.floor;
            if (tile == 0)
            {
                c = Color(.13f, .16f, .14f);
            }
            if (tile == 4)
            {
                c = Color(c.r + .08f, c.g + .04f, c.b + .015f);
            }
            const unsigned hash =
                (unsigned(x) * 73856093u) ^ (unsigned(z) * 19349663u) ^ map.seed;
            const bool stone = tile == 1 || tile == 4;
            const float kind = water ? float(Material::Water)
                                : stone  ? float(Material::Paving)
                                         : float(Material::Earth);
            int layer = -1;
            if (surfaces && !water)
            {
                layer = stone ? stoneLayer : (region.style == 5 ? contaminationLayer : soilLayer);
            }

            unsigned shoreMask = 0;
            if (water)
            {
                // West, east, north, south, then NW, NE, SW, SE. Corners keep the
                // distance to shore continuous across adjoining water tiles.
                constexpr int offsets[][2] = {
                    {-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
                for (unsigned i = 0; i < 8; ++i)
                {
                    if (map.Tile(x + offsets[i][0], z + offsets[i][1]) != 2)
                    {
                        shoreMask |= 1u << i;
                    }
                }
            }
            // Lift stone approach tiles while retaining each district's floor palette.
            const float textureBase = tile == 4 ? .76f : tile == 1 ? .71f : .65f;
            const Color tint = layer < 0 ? c
                                        : Color(textureBase + 1.2f * c.r, textureBase + 1.2f * c.g,
                                                textureBase + 1.2f * c.b);
            const auto p = [](float x, float z)
            {
                return Vec3{x, Height(x, z), z};
            };
            const Vec3 a = p(float(x), float(z)), b = p(x + 1.f, float(z)),
                       d = p(float(x), z + 1.f), e = p(x + 1.f, z + 1.f);
            const auto tri = [&](Vec3 p0, Vec3 p1, Vec3 p2)
            {
                const Vec3 normal = Normalize(Cross(p1 - p0, p2 - p0));
                for (Vec3 pos : {p0, p1, p2})
                {
                    // Continuous pigment and contact shade shared across chunk edges.
                    const int px = int(pos.x), pz = int(pos.z);
                    const int walls = int(map.Tile(px, pz) == 0) + int(map.Tile(px - 1, pz) == 0) +
                                      int(map.Tile(px, pz - 1) == 0) +
                                      int(map.Tile(px - 1, pz - 1) == 0);
                    const float stain = std::sin(pos.x * .46f + pos.z * .21f) *
                                        std::cos(pos.z * .69f - pos.x * .22f);
                    const float variation = water ? 1.f : 1.f + stain * .14f - walls * .105f;
                    Vertex3D vertex{pos, normal, tint.r * variation, tint.g * variation,
                                    tint.b * variation, kind};
                    if (water)
                    {
                        // Water does not sample texture arrays. Carry tile-local UVs and
                        // the shoreline mask in the existing vertex fields.
                        vertex.uvLayer = {pos.x - x, pos.z - z, -1.f};
                        vertex.metallic = float(shoreMask);
                    }
                    else if (layer >= 0)
                    {
                        const float warp = stone ? .01f : .12f;
                        vertex.uvLayer = {pos.x * .5f + warp * std::sin(pos.z * .75f),
                                          pos.z * .5f + warp * std::cos(pos.x * .61f),
                                          float(layer)};
                    }
                    mesh->vertices.push_back(vertex);
                }
            };
            tri(a, d, b);
            tri(b, d, e);
            // Batch small wind-blown tufts with the terrain. No per-blade actors.
            if (tile == 3 && hash % 5u < 2u)
            {
                const float gx = x + .25f + ((hash >> 8) & 255u) / 510.f;
                const float gz = z + .25f + ((hash >> 16) & 255u) / 510.f;
                const float root = Height(gx, gz) - .026f;
                const Vec3 tip = region.style == 5 ? Vec3{.54f, .23f, .16f}
                                 : region.style == 3 ? Vec3{.28f, .54f, .44f}
                                                     : Vec3{.52f, .54f, .28f};
                const Vec3 up{0, .8f, .6f};
                const float grass = float(Material::Grass);
                for (int blade = -2; blade <= 2; ++blade)
                {
                    const float tx = gx + blade * .056f;
                    const float tz = gz + (blade % 2) * .08f;
                    const float rise = .23f + ((hash >> (blade + 3)) & 15u) * .012f;
                    mesh->vertices.push_back({{tx - .033f, root, tz}, up, .09f, .10f, .07f, grass});
                    mesh->vertices.push_back({{tx + .033f, root, tz}, up, .09f, .10f, .07f, grass});
                    mesh->vertices.push_back({{tx + blade * .06f, root + rise, tz - .07f},
                                              up, tip.x, tip.y, tip.z, grass, {0, 1, -1}});
                }
            }
        }
    }
    return mesh;
}

void Terrain3D::Draw(Renderer& r, const RandomLevelMap& map)
{
    PROFILE_SCOPE(Ground);
    static constexpr float Margin = 240;
    const auto& camera = r.Camera();
    const float reachX = (camera.width * .5f + Margin) / camera.pixelsPerUnit + 2;
    const float reachZ = (camera.height * .5f + Margin) /
                             (camera.pixelsPerUnit * std::sin(Camera3D::Elevation)) + 3;
    const auto index = [](float position, int dimension)
    {
        return std::clamp(int(std::floor(position / ChunkSize)), 0, (dimension - 1) / ChunkSize);
    };
    const int left = index(camera.target.x - reachX, map.Width);
    const int right = index(camera.target.x + reachX, map.Width);
    const int top = index(camera.target.z - reachZ, map.Height);
    const int bottom = index(camera.target.z + reachZ, map.Height);
    for (int z = top; z <= bottom; ++z)
    {
        for (int x = left; x <= right; ++x)
        {
            const int cx = x * ChunkSize, cz = z * ChunkSize;
            const Vec3 minimum{float(cx), -.65f, float(cz)};
            const Vec3 maximum{float(std::min(cx + ChunkSize, map.Width)), 1.f,
                               float(std::min(cz + ChunkSize, map.Height))};
            if (!camera.Visible(minimum, maximum, Margin))
            {
                continue;
            }
            const int key = z * map.Width + x;
            auto found = chunks.find(key);
            if (found == chunks.end())
            {
                found = chunks.emplace(key, BuildChunk(map, cx, cz)).first;
            }
            r.Submit3D(found->second);
        }
    }

    for (auto it = chunks.begin(); it != chunks.end();)
    {
        const int x = it->first % map.Width, z = it->first / map.Width;
        if (x < left - 2 || x > right + 2 || z < top - 2 || z > bottom + 2)
        {
            it = chunks.erase(it);
        }
        else
        {
            ++it;
        }
    }
}
