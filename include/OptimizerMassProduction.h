#pragma once

#include "OptimizerTypes.h"

#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ncfr::optimizer_detail {

enum class MassProductionLayerFailure
{
    None,
    MissingFuel,
    NotRunning,
    UnsafeFlux,
    CrossLayerLink,
    InvalidActivationMaterial,
    MissingIgnitionSource,
    InvalidSourceTarget,
    IgnitionNotPropagated
};

struct MassProductionLayerReport
{
    int layerIndex = -1;
    int fuelY = 0;
    int expectedFuelCells = 0;
    int runningFuelCells = 0;
    int requiredSourceCount = 0;
    int effectiveSourceCount = 0;
    int ignitionComponents = 0;
    int propagatedFuelCells = 0;
    double minimumFlux = 0.0;
    double maximumFlux = 0.0;
    MassProductionLayerFailure failure = MassProductionLayerFailure::None;
};

struct MassProductionFuelNode
{
    int fuelX = 0;
    int layerIndex = 0;
    int fuelZ = 0;
    int gridIndex = -1;
    Pos position;
    int chainInstanceIndex = -1;
    int chainPosition = -1;
    int fuelIndex = -1;
};

struct MassProductionChainPlan
{
    int chainIndex = -1;
    int layerIndex = 0;
    int copyIndex = 0;
    int segmentIndex = 0;
    bool mirrored = false;
    int rootFuelOrdinal = -1;
    int terminalFuelOrdinal = -1;
    int rootDirection = -1;
    std::vector<int> fuelOrdinals;
};

struct MassProductionGeometryPlan
{
    int horizontalPitch = 0;
    int verticalPitch = 0;
    int internalA = 0;
    int internalB = 0;
    int internalC = 0;
    std::vector<int> chainGapLengths;
    std::vector<MassProductionFuelNode> fuelNodes;
    std::vector<MassProductionChainPlan> chains;
    std::vector<Pos> coolingAccessPositions;
    std::vector<Pos> connectionCorridorPositions;
};

struct MassProductionLinePlan
{
    int chainIndex = -1;
    int firstFuelIndex = -1;
    int secondFuelIndex = -1;
    int direction = 0;
    std::vector<Pos> moderatorPositions;
    std::vector<int> moderatorTypes;
    double estimatedFlux = 0.0;
};

struct MassProductionReflectorChannel
{
    int chainIndex = -1;
    int fuelIndex = -1;
    int direction = 0;
    std::vector<Pos> moderatorPositions;
    std::vector<int> moderatorTypes;
    Pos reflectorPosition;
    int reflectorType = -1;
    double estimatedFlux = 0.0;
};

struct MassProductionLayerActivationPlan
{
    int layerIndex = 0;
    int fuelY = 0;
    std::vector<int> chainIndices;
    std::vector<int> fuelIndices;
    std::vector<Pos> sourcePositions;
    std::vector<int> sourceTargetIndices;
    std::vector<int> seededFuelIndices;
    std::vector<MassProductionReflectorChannel> reflectorChannels;
    std::vector<MassProductionLinePlan> fuelLines;
};

struct MassProductionActivationPlan
{
    MassProductionGeometryPlan geometry;
    std::vector<MassProductionLayerActivationPlan> layers;
    std::vector<Pos> layerOrigins;
    StateVector protectedPositions;
    std::vector<MassProductionLinePlan> chainTemplateLines;
    std::vector<MassProductionReflectorChannel> chainTemplateReflectors;
};

struct MassProductionActivationCandidate
{
    Grid grid;
    MassProductionActivationPlan plan;
    std::vector<MassProductionLayerReport> reports;

    MassProductionActivationCandidate(Grid initialGrid,
                                      MassProductionActivationPlan activationPlan,
                                      std::vector<MassProductionLayerReport> layerReports)
        : grid(std::move(initialGrid)),
          plan(std::move(activationPlan)),
          reports(std::move(layerReports))
    {
    }
};

struct MassProductionCoolingCandidate
{
    Grid grid;
    FuelSimulation simulation;
};

enum class MassProductionSearchStage
{
    None,
    Geometry,
    FuelPlacement,
    ActivationMaterial,
    ActivationValidation,
    Cooling,
    Connection,
    Finalization
};

struct MassProductionSearchFailure
{
    MassProductionSearchStage stage = MassProductionSearchStage::None;
    MassProductionLayerFailure layerFailure = MassProductionLayerFailure::None;
    int layerIndex = -1;
    Pos position;
    std::string reason;
};

using MassProductionActivationCandidateVisitor =
    std::function<bool(MassProductionActivationCandidate&&)>;
[[nodiscard]] std::vector<MassProductionGeometryPlan> enumerateMassProductionGeometries(
    const MassProductionSpec& spec,
    const ReactorSizeLimits& maximumSize = {});
[[nodiscard]] Grid placeMassProductionFuels(
    const BuildRequest& request,
    const MassProductionGeometryPlan& geometry,
    const std::atomic_bool* cancelRequested = nullptr);
[[nodiscard]] std::optional<MassProductionActivationCandidate> findMassProductionActivation(
    const BuildRequest& request,
    const std::atomic_bool* cancelRequested = nullptr,
    MassProductionSearchFailure* lastFailure = nullptr);
[[nodiscard]] bool visitMassProductionActivationCandidates(
    const BuildRequest& request,
    const MassProductionActivationCandidateVisitor& visitor,
    const std::atomic_bool* cancelRequested = nullptr,
    MassProductionSearchFailure* lastFailure = nullptr);
[[nodiscard]] std::vector<MassProductionLayerReport> validateMassProductionActivation(
    const Grid& grid,
    const BuildRequest& request,
    const MassProductionActivationPlan& plan,
    const std::atomic_bool* cancelRequested = nullptr);

[[nodiscard]] std::optional<MassProductionCoolingCandidate> fillMassProductionCooling(
    Grid grid,
    const BuildRequest& request,
    const MassProductionActivationPlan& plan,
    const std::atomic_bool* cancelRequested = nullptr,
    MassProductionSearchFailure* failure = nullptr);
[[nodiscard]] std::optional<MassProductionCoolingCandidate> connectMassProductionHeatingClusters(
    Grid grid,
    FuelSimulation simulation,
    const BuildRequest& request,
    MassProductionActivationPlan& plan,
    const std::atomic_bool* cancelRequested = nullptr,
    MassProductionSearchFailure* failure = nullptr);
[[nodiscard]] OptimizationResult finalizeMassProduction(
    Grid grid,
    const BuildRequest& request,
    const MassProductionActivationPlan& plan,
    const std::atomic_bool* cancelRequested = nullptr);
[[nodiscard]] OptimizationResult optimizeMassProductionLayout(
    const BuildRequest& request,
    const std::atomic_bool* cancelRequested = nullptr);

} // namespace ncfr::optimizer_detail
