#pragma once
#include "WorldRenderer3D.h"
#include <unordered_map>
class RandomLevelMap;

class Terrain3D
{
  public:
    static float Height(float x, float z);
    void Reset(const std::shared_ptr<SurfaceSet3D>& surfaces, bool dynamicContamination);
    void Draw(Renderer& renderer, const RandomLevelMap& map);

  private:
    static constexpr int ChunkSize = 16;
    std::shared_ptr<Geometry3D> BuildChunk(const RandomLevelMap& map, int cx, int cz) const;
    std::shared_ptr<SurfaceSet3D> surfaces;
    std::unordered_map<int, std::shared_ptr<Geometry3D>> chunks;
    int stoneLayer = 0, soilLayer = 0, contaminationLayer = 0;
};
