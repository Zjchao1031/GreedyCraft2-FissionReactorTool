#pragma once

#include "Data.h"
#include "Grid.h"

#include <atomic>
#include <exception>
#include <optional>
#include <utility>
#include <vector>

namespace ncfr {

struct FuelSimulation;

inline constexpr int kMassProductionMinCellsPerAxis = 2;
inline constexpr int kMassProductionMaxCellsPerAxis = 32;
inline constexpr int kMassProductionMaxHeightCells = 32;
inline constexpr int kMinReactorFrameSize = 3;
inline constexpr int kDefaultReactorFrameSize = 64;
inline constexpr int kMaxReactorFrameSize = 64;
// 外壳在内部网格的每个轴两端各占一层。
inline constexpr int kMaxReactorInteriorSize = kMaxReactorFrameSize - 2;
inline constexpr int kMassProductionMaxInternalHeight = kMaxReactorInteriorSize;

struct ReactorSizeLimits
{
    int lengthX = kDefaultReactorFrameSize;
    int widthZ = kDefaultReactorFrameSize;
    int heightY = kDefaultReactorFrameSize;

    [[nodiscard]] int interiorA() const noexcept
    {
        return lengthX - 2;
    }

    [[nodiscard]] int interiorB() const noexcept
    {
        return heightY - 2;
    }

    [[nodiscard]] int interiorC() const noexcept
    {
        return widthZ - 2;
    }
};

struct MassProductionSpec
{
    int lengthCells = 0;
    int widthCells = 0;
    int heightCells = 0;

    [[nodiscard]] int cellCount() const
    {
        return lengthCells * widthCells * heightCells;
    }
};

struct BuildRequest
{
    std::vector<int> fuelIndices;
    std::vector<int> selectedModeratorTypeIndices;
    std::vector<int> selectedReflectorTypeIndices;
    int irradiatorRecipeIndex = defaultIrradiatorRecipeIndex();
    std::optional<MassProductionSpec> massProduction;
    ReactorSizeLimits maximumSize;
};

class OptimizationCanceled : public std::exception {
public:
    const char* what() const noexcept override { return "已取消生成方案。"; }
};

struct OptimizationResult {
    Grid grid;
    BuildRequest request;
    long long coolingMargin = 0;
    int usefulBlocks = 0;
    int disconnectedFunctionalBlocks = 0;
    int functionalIrradiators = 0;
    int requiredSourceCount = 0;
    int effectiveSourceCount = 0;
    double irradiatorFlux = 0.0;
    bool partialResult = false;

    explicit OptimizationResult(Grid initial) : grid(std::move(initial)) {}
    OptimizationResult(Grid initial, BuildRequest buildRequest) : grid(std::move(initial)), request(std::move(buildRequest)) {}
};

int requiredSourceCount(const BuildRequest& request);
long long irradiatorInputRawHeating(const BuildRequest& request);
bool isFinalReactorValid(const Grid& grid, const BuildRequest& request,
                         const FuelSimulation& sim);
OptimizationResult optimizeLayout(const BuildRequest& request, const std::atomic_bool* cancelRequested = nullptr);

} // namespace ncfr
