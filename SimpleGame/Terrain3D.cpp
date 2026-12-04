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
    mesh->maximum = {float(endX), .65f, float(endZ)};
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
            const float variation = water ? 1.f : .87f + float(hash % 19) * .01f;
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
                        vertex.uvLayer = {pos.x * .5f, pos.z * .5f, float(layer)};
                    }
                    mesh->vertices.push_back(vertex);
                }
            };
            tri(a, d, b);
            tri(b, d, e);
        }
    }
    return mesh;
}

void Terrain3D::Draw(Renderer& r, const RandomLevelMap& map)
{
    PROFILE_SCOPE(Ground);
    static constexpr float Margin = 240;
    const auto& camera = r.Camera();
    // The fixed quarter-view camera projects a rectangle on the ground. Use a
    // conservative square first, then the same projected bounds as other meshes.
    const float reach =
        (float(camera.width + camera.height) * .5f + 2 * Margin) / camera.pixelsPerUnit * 2 + 4;
    const auto index = [](float position, int dimension)
    {
        return std::clamp(int(std::floor(position / ChunkSize)), 0, (dimension - 1) / ChunkSize);
    };
    const int left = index(camera.target.x - reach, map.Width);
    const int right = index(camera.target.x + reach, map.Width);
    const int top = index(camera.target.z - reach, map.Height);
    const int bottom = index(camera.target.z + reach, map.Height);
    for (int z = top; z <= bottom; ++z)
    {
        for (int x = left; x <= right; ++x)
        {
            const int cx = x * ChunkSize, cz = z * ChunkSize;
            const Vec3 minimum{float(cx), -.65f, float(cz)};
            const Vec3 maximum{float(std::min(cx + ChunkSize, map.Width)), .65f,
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
