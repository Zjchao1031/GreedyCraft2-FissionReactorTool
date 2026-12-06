#include "OptimizerMassProduction.h"

#include "Data.h"
#include "NeutronLineTraversal.h"
#include "Optimizer.h"
#include "OptimizerCommon.h"
#include "OptimizerConductorBridge.h"
#include "OptimizerCooling.h"
#include "OptimizerDirectional.h"
#include "Perf.h"
#include "ReactorAssembly.h"
#include "ReactorMetrics.h"
#include "Simulator.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace ncfr::optimizer_detail {
namespace {

constexpr const char* kMassProductionNoSolution = "无符合要求的方案";
constexpr double kMassProductionFluxEpsilon = 1e-9;
constexpr ImproveOptions kMassProductionCoolingImproveOptions{1, 1, 64};
constexpr int kMassProductionLayerAnchor = 3;

std::optional<MassProductionActivationPlan> remapMassProductionPlan(
    const Grid& oldGrid,
    const InteriorCompactionResult& compaction,
    const MassProductionActivationPlan& source)
{
    const Grid& grid = compaction.grid;
    std::vector<int> indexMap(static_cast<size_t>(oldGrid.volume()), -1);
    for (const Pos& position : oldGrid.interiorPositions())
    {
        const int oldIndex = oldGrid.index(position.x, position.y, position.z);
        const std::optional<Pos> mapped = compaction.mapPosition(position);
        if (mapped.has_value() && grid.isInterior(mapped->x, mapped->y, mapped->z))
        {
            indexMap.at(static_cast<size_t>(oldIndex)) = grid.index(mapped->x, mapped->y, mapped->z);
            continue;
        }
        if (oldGrid.atIndex(oldIndex).kind != BlockKind::Empty)
        {
            return std::nullopt;
        }
    }
    const auto mapIndex = [&indexMap](int index) -> int
    {
        if (index < 0 || index >= static_cast<int>(indexMap.size()))
        {
            return -1;
        }
        return indexMap.at(static_cast<size_t>(index));
    };

    MassProductionActivationPlan plan = source;
    plan.geometry.internalA = grid.internalA();
    plan.geometry.internalB = grid.internalB();
    plan.geometry.internalC = grid.internalC();
    for (MassProductionFuelNode& node : plan.geometry.fuelNodes)
    {
        const std::optional<Pos> mapped = compaction.mapPosition(node.position);
        if (!mapped.has_value() || !grid.isInterior(mapped->x, mapped->y, mapped->z))
        {
            return std::nullopt;
        }
        node.position = *mapped;
        node.gridIndex = grid.index(mapped->x, mapped->y, mapped->z);
    }
    for (MassProductionLayerActivationPlan& layer : plan.layers)
    {
        for (int& index : layer.fuelIndices)
        {
            index = mapIndex(index);
            if (index < 0)
            {
                return std::nullopt;
            }
        }
        if (!layer.fuelIndices.empty())
        {
            const int fuelIndex = layer.fuelIndices.front();
            const int fuelYZ = fuelIndex / grid.width();
            layer.fuelY = fuelYZ % grid.height();
        }
        for (MassProductionLinePlan& line : layer.fuelLines)
        {
            line.firstFuelIndex = mapIndex(line.firstFuelIndex);
            line.secondFuelIndex = mapIndex(line.secondFuelIndex);
            if (line.firstFuelIndex < 0 || line.secondFuelIndex < 0)
            {
                return std::nullopt;
            }
            for (Pos& position : line.moderatorPositions)
            {
                const std::optional<Pos> mapped = compaction.mapPosition(position);
                if (!mapped.has_value() || !grid.isInterior(mapped->x, mapped->y, mapped->z))
                {
                    return std::nullopt;
                }
                position = *mapped;
            }
        }
        for (MassProductionReflectorChannel& channel : layer.reflectorChannels)
        {
            channel.fuelIndex = mapIndex(channel.fuelIndex);
            if (channel.fuelIndex < 0)
            {
                return std::nullopt;
            }
            for (Pos& position : channel.moderatorPositions)
            {
                const std::optional<Pos> mapped = compaction.mapPosition(position);
                if (!mapped.has_value() || !grid.isInterior(mapped->x, mapped->y, mapped->z))
                {
                    return std::nullopt;
                }
                position = *mapped;
            }
            const std::optional<Pos> reflector = compaction.mapPosition(channel.reflectorPosition);
            if (!reflector.has_value() || !grid.isInterior(reflector->x, reflector->y, reflector->z))
            {
                return std::nullopt;
            }
            channel.reflectorPosition = *reflector;
        }
        for (Pos& sourcePosition : layer.sourcePositions)
        {
            const std::optional<Pos> mapped = compaction.mapPosition(sourcePosition);
            if (!mapped.has_value() || !grid.isBoundary(mapped->x, mapped->y, mapped->z))
            {
                return std::nullopt;
            }
            sourcePosition = *mapped;
        }
        for (int& index : layer.sourceTargetIndices)
        {
            index = mapIndex(index);
            if (index < 0)
            {
                return std::nullopt;
            }
        }
        for (int& index : layer.seededFuelIndices)
        {
            index = mapIndex(index);
            if (index < 0)
            {
                return std::nullopt;
            }
        }
    }
    const auto remapOptionalPositions = [&](std::vector<Pos>& positions)
    {
        std::vector<Pos> remapped;
        remapped.reserve(positions.size());
        for (const Pos& position : positions)
        {
            const std::optional<Pos> mapped = compaction.mapPosition(position);
            if (mapped.has_value() && grid.isInterior(mapped->x, mapped->y, mapped->z))
            {
                remapped.push_back(*mapped);
            }
        }
        positions = std::move(remapped);
    };
    remapOptionalPositions(plan.geometry.coolingAccessPositions);
    remapOptionalPositions(plan.geometry.connectionCorridorPositions);
    if (plan.layers.size() >= 2U)
    {
        plan.geometry.verticalPitch = plan.layers.at(1).fuelY - plan.layers.at(0).fuelY;
    }

    plan.layerOrigins.assign(plan.layers.size(), Pos{});
    std::vector<bool> initializedOrigins(plan.layers.size(), false);
    for (const MassProductionFuelNode& node : plan.geometry.fuelNodes)
    {
        Pos& origin = plan.layerOrigins.at(static_cast<size_t>(node.layerIndex));
        if (!initializedOrigins.at(static_cast<size_t>(node.layerIndex)))
        {
            origin = Pos{
                node.position.x - kMassProductionLayerAnchor,
                node.position.y - kMassProductionLayerAnchor,
                node.position.z - kMassProductionLayerAnchor,
            };
            initializedOrigins.at(static_cast<size_t>(node.layerIndex)) = true;
        }
    }
    plan.protectedPositions.assign(static_cast<size_t>(grid.volume()), 0U);
    const auto markProtected = [&](const Pos& position)
    {
        if (grid.inBounds(position.x, position.y, position.z))
        {
            plan.protectedPositions.at(static_cast<size_t>(grid.index(position.x, position.y, position.z))) = 1U;
        }
    };
    for (const MassProductionFuelNode& node : plan.geometry.fuelNodes)
    {
        markProtected(node.position);
    }
    for (const MassProductionLayerActivationPlan& layer : plan.layers)
    {
        for (const MassProductionLinePlan& line : layer.fuelLines)
        {
            for (const Pos& position : line.moderatorPositions)
            {
                markProtected(position);
            }
        }
        for (const MassProductionReflectorChannel& channel : layer.reflectorChannels)
        {
            for (const Pos& position : channel.moderatorPositions)
            {
                markProtected(position);
            }
            markProtected(channel.reflectorPosition);
        }
        for (const Pos& position : layer.sourcePositions)
        {
            markProtected(position);
        }
    }
    return plan;
}

Pos positionForIndex(const Grid& grid, int index)
{
    const int x = index % grid.width();
    const int yz = index / grid.width();
    return {x, yz % grid.height(), yz / grid.height()};
}

bool nearlyEqual(double lhs, double rhs)
{
    return std::abs(lhs - rhs) <= kMassProductionFluxEpsilon;
}

void recordStageFailure(MassProductionSearchFailure* failure,
                        MassProductionSearchStage stage,
                        std::string reason)
{
    if (failure == nullptr)
    {
        return;
    }
    *failure = {stage, MassProductionLayerFailure::None, -1, {}, std::move(reason)};
}

bool hasRunningSafeFuels(const Grid& grid, const FuelSimulation& simulation)
{
    return simulation.fuelCells > 0 &&
           simulation.runningCells == simulation.fuelCells &&
           hasSafeFuelFlux(grid, simulation);
}

bool activationSurvivesSupport(const Grid& grid,
                               const BuildRequest&,
                               const MassProductionActivationPlan& plan,
                               const FuelSimulation& simulation)
{
    if (plan.protectedPositions.size() != static_cast<size_t>(grid.volume()) ||
        !hasRunningSafeFuels(grid, simulation) ||
        hasInvalidSinks(grid, simulation))
    {
        return false;
    }

    std::set<std::pair<int, int>> expectedFuelEdges;
    for (const MassProductionLayerActivationPlan& layer : plan.layers)
    {
        for (const MassProductionLinePlan& line : layer.fuelLines)
        {
            expectedFuelEdges.insert({
                std::min(line.firstFuelIndex, line.secondFuelIndex),
                std::max(line.firstFuelIndex, line.secondFuelIndex),
            });
        }
    }

    for (const MassProductionLayerActivationPlan& layer : plan.layers)
    {
        if (layer.sourcePositions.size() != layer.sourceTargetIndices.size())
        {
            return false;
        }
        for (size_t index = 0; index < layer.sourcePositions.size(); ++index)
        {
            const Pos& source = layer.sourcePositions.at(index);
            if (!grid.inBounds(source.x, source.y, source.z) ||
                grid.at(source.x, source.y, source.z).kind != BlockKind::Source ||
                sourcePrimingTargetIndex(grid, source) != layer.sourceTargetIndices.at(index))
            {
                return false;
            }
        }

        for (const MassProductionLinePlan& line : layer.fuelLines)
        {
            if (line.firstFuelIndex < 0 || line.firstFuelIndex >= grid.volume() ||
                line.secondFuelIndex < 0 || line.secondFuelIndex >= grid.volume() ||
                line.direction < 0 || line.direction >= static_cast<int>(kNeutronLineDirections.size()))
            {
                return false;
            }
            const Fuel& firstFuel = fuels().at(static_cast<size_t>(grid.atIndex(line.firstFuelIndex).type));
            const Fuel& secondFuel = fuels().at(static_cast<size_t>(grid.atIndex(line.secondFuelIndex).type));
            const NeutronLineResult result =
                traceNeutronLine(grid, firstFuel, positionForIndex(grid, line.firstFuelIndex), kNeutronLineDirections.at(static_cast<size_t>(line.direction)));
            if (result.endpoint != NeutronLineEndpoint::FuelCell ||
                result.targetIndex != line.secondFuelIndex ||
                !nearlyEqual(result.flux, line.estimatedFlux) ||
                result.flux + kMassProductionFluxEpsilon < secondFuel.criticality ||
                result.flux > 2.0 * secondFuel.criticality + kMassProductionFluxEpsilon)
            {
                return false;
            }
        }

        for (const MassProductionReflectorChannel& channel : layer.reflectorChannels)
        {
            if (channel.fuelIndex < 0 || channel.fuelIndex >= grid.volume() ||
                channel.direction < 0 || channel.direction >= static_cast<int>(kNeutronLineDirections.size()))
            {
                return false;
            }
            const Fuel& fuel = fuels().at(static_cast<size_t>(grid.atIndex(channel.fuelIndex).type));
            const NeutronLineResult result =
                traceNeutronLine(grid, fuel, positionForIndex(grid, channel.fuelIndex), kNeutronLineDirections.at(static_cast<size_t>(channel.direction)));
            if (result.endpoint != NeutronLineEndpoint::Reflector ||
                result.targetIndex != grid.index(channel.reflectorPosition.x, channel.reflectorPosition.y, channel.reflectorPosition.z))
            {
                return false;
            }
        }
    }

    for (const MassProductionFuelNode& node : plan.geometry.fuelNodes)
    {
        const Block& block = grid.atIndex(node.gridIndex);
        if (block.kind != BlockKind::FuelCell ||
            block.type != node.fuelIndex ||
            !simulation.functionalCells.at(static_cast<size_t>(node.gridIndex)))
        {
            return false;
        }
        const Fuel& fuel = fuels().at(static_cast<size_t>(block.type));
        for (const Pos& direction : kNeutronLineDirections)
        {
            const NeutronLineResult result =
                traceNeutronLine(grid, fuel, node.position, direction);
            if (result.endpoint != NeutronLineEndpoint::FuelCell)
            {
                continue;
            }
            const std::pair<int, int> edge{
                std::min(node.gridIndex, result.targetIndex),
                std::max(node.gridIndex, result.targetIndex),
            };
            if (expectedFuelEdges.find(edge) == expectedFuelEdges.end() ||
                positionForIndex(grid, result.targetIndex).y != node.position.y)
            {
                return false;
            }
        }
    }
    return true;
}

bool protectedLayoutPreserved(const Grid& candidate,
                              const Grid& baseline,
                              const StateVector& protectedPositions)
{
    if (candidate.volume() != baseline.volume() ||
        protectedPositions.size() != static_cast<size_t>(baseline.volume()))
    {
        return false;
    }
    for (const Pos& pos : baseline.interiorPositions())
    {
        const int index = baseline.index(pos.x, pos.y, pos.z);
        if (!protectedPositions.at(static_cast<size_t>(index)))
        {
            continue;
        }
        const Block& candidateBlock = candidate.atIndex(index);
        const Block& baselineBlock = baseline.atIndex(index);
        if (candidateBlock.kind != baselineBlock.kind ||
            candidateBlock.type != baselineBlock.type)
        {
            return false;
        }
    }
    return true;
}

MassProductionCoolingCandidate expandMassProductionCooling(
    Grid grid,
    const BuildRequest& request,
    const MassProductionActivationPlan& plan,
    const std::atomic_bool* cancelRequested)
{
    const Grid protectedBaseline = grid;
    const std::vector<SourcePrimingTarget> expectedSourceTargets =
        sourcePrimingTargets(grid);
    const std::function<bool(Grid&)> preserveGrid =
        [protectedBaseline, protectedPositions = plan.protectedPositions, expectedSourceTargets](Grid& candidate)
        {
            const bool layoutPreserved =
                protectedLayoutPreserved(candidate, protectedBaseline, protectedPositions);
            const bool sourcesPreserved =
                matchesSourcePrimingTargets(candidate, expectedSourceTargets);
            return layoutPreserved && sourcesPreserved;
        };
    const CoolingExpansionStateValidator stateValidator =
        [&request, &plan](const Grid& candidate, const FuelSimulation& simulation)
        {
            return activationSurvivesSupport(candidate, request, plan, simulation);
        };
    grid = expandCoolingWithPreserver(std::move(grid), preserveGrid, cancelRequested, kCoolingExpansionOptions, false, CoolingValidationPolicy::Overall, stateValidator);
    throwIfCancelled(cancelRequested);
    pruneInactiveSupport(grid, &plan.protectedPositions);
    FuelSimulation simulation = simulateMixedFuel(grid);
    return MassProductionCoolingCandidate{
        std::move(grid), std::move(simulation)};
}

bool isMassProductionOperating(const Grid& grid, const FuelSimulation& simulation)
{
    return hasRunningSafeFuels(grid, simulation) &&
           hasOverallCoolingMargin(simulation) &&
           simulation.minClusterMargin >= 0 &&
           simulation.disconnectedFunctionalBlocks == 0 &&
           !hasInvalidSinks(grid, simulation) &&
           evaluateHeatingClusterWallConnections(grid, simulation).allConnected();
}

#ifndef NDEBUG
std::string simulationDetail(const char* stage,
                             const Grid& grid,
                             const FuelSimulation& simulation)
{
    const WallConnectionResult wall =
        evaluateHeatingClusterWallConnections(grid, simulation);
    std::ostringstream stream;
    stream << "stage=" << stage
           << " grid=" << grid.internalA() << "x" << grid.internalB() << "x" << grid.internalC()
           << " fuelCells=" << simulation.fuelCells
           << " runningCells=" << simulation.runningCells
           << " rawHeating=" << simulation.rawHeating
           << " cooling=" << simulation.cooling
           << " overallMargin=" << overallCoolingMargin(simulation)
           << " minMargin=" << simulation.minClusterMargin
           << " disconnected=" << simulation.disconnectedFunctionalBlocks
           << " invalidSinks=" << (hasInvalidSinks(grid, simulation) ? 1 : 0)
           << " heatingClusters=" << wall.heatingClusters
           << " wallDisconnected=" << wall.disconnectedHeatingClusters;
    return stream.str();
}
#endif

} // namespace

std::optional<MassProductionCoolingCandidate> fillMassProductionCooling(
    Grid grid,
    const BuildRequest& request,
    const MassProductionActivationPlan& plan,
    const std::atomic_bool* cancelRequested,
    MassProductionSearchFailure* failure)
{
    NCFR_PERF_SCOPE(massProductionFillNs);
    if (!request.massProduction.has_value())
    {
        throw std::invalid_argument("量产散热填充只能用于量产模式。");
    }
    validateRequest(request);
    throwIfCancelled(cancelRequested);
    if (plan.protectedPositions.size() != static_cast<size_t>(grid.volume()))
    {
        throw std::invalid_argument("量产激活保护掩码与网格尺寸不一致。");
    }

    const SupportBlockOptions supportOptions{
        request.selectedModeratorTypeIndices,
        request.selectedReflectorTypeIndices,
    };
    const StateVector protectedPositions = plan.protectedPositions;
    fillSupportBlocks(grid, &supportOptions, &protectedPositions);
    pruneInactiveSupport(grid, &protectedPositions);
    FuelSimulation simulation = simulateMixedFuel(grid);
    throwIfCancelled(cancelRequested);
#ifndef NDEBUG
    NCFR_PERF_CHECKPOINT("massProduction.cooling.fill", simulationDetail("fill", grid, simulation).c_str());
#endif
    if (!activationSurvivesSupport(grid, request, plan, simulation) ||
        hasInvalidSinks(grid, simulation))
    {
        recordStageFailure(failure, MassProductionSearchStage::Cooling, "动态拼合后的激活或散热器校验失败。");
        return std::nullopt;
    }
    if (hasOverallCoolingMargin(simulation))
    {
        return MassProductionCoolingCandidate{std::move(grid), std::move(simulation)};
    }

    const long long coolingMarginBeforeExpansion =
        overallCoolingMargin(simulation);
    long long expandedCoolingMargin = coolingMarginBeforeExpansion;
    MassProductionCoolingCandidate expanded =
        expandMassProductionCooling(std::move(grid), request, plan, cancelRequested);
    grid = std::move(expanded.grid);
    simulation = std::move(expanded.simulation);
    expandedCoolingMargin = overallCoolingMargin(simulation);
#ifndef NDEBUG
    NCFR_PERF_CHECKPOINT("massProduction.cooling.expand", simulationDetail("expand", grid, simulation).c_str());
#endif
    if (activationSurvivesSupport(grid, request, plan, simulation) &&
        hasOverallCoolingMargin(simulation) &&
        !hasInvalidSinks(grid, simulation))
    {
        return MassProductionCoolingCandidate{
            std::move(grid), std::move(simulation)};
    }

    if (expandedCoolingMargin <= coolingMarginBeforeExpansion)
    {
        grid = improveSupportBlocks(
            std::move(grid), cancelRequested, kMassProductionCoolingImproveOptions, &supportOptions, &protectedPositions, false, CoolingValidationPolicy::Overall);
        throwIfCancelled(cancelRequested);
        pruneInactiveSupport(grid, &protectedPositions);
        simulation = simulateMixedFuel(grid);
    }
#ifndef NDEBUG
    NCFR_PERF_CHECKPOINT("massProduction.cooling.final", simulationDetail("final", grid, simulation).c_str());
#endif
    if (activationSurvivesSupport(grid, request, plan, simulation) &&
        hasOverallCoolingMargin(simulation) &&
        !hasInvalidSinks(grid, simulation))
    {
        return MassProductionCoolingCandidate{std::move(grid), std::move(simulation)};
    }

    std::ostringstream reason;
    reason << "量产散热处理后总体冷却不足：运行 "
           << simulation.runningCells << "/" << simulation.fuelCells
           << "，总体散热余量 " << overallCoolingMargin(simulation) << " H/t";
    recordStageFailure(failure, MassProductionSearchStage::Cooling, reason.str());
    return std::nullopt;
}

std::optional<MassProductionCoolingCandidate> connectMassProductionHeatingClusters(
    Grid grid,
    FuelSimulation simulation,
    const BuildRequest& request,
    MassProductionActivationPlan& plan,
    const std::atomic_bool* cancelRequested,
    MassProductionSearchFailure* failure)
{
    NCFR_PERF_SCOPE(massProductionConnectionNs);
    if (!request.massProduction.has_value())
    {
        throw std::invalid_argument("量产发热集群连接只能用于量产模式。");
    }
    validateRequest(request);
    throwIfCancelled(cancelRequested);
    if (!activationSurvivesSupport(grid, request, plan, simulation))
    {
        recordStageFailure(failure, MassProductionSearchStage::Connection, "散热填充后激活图或燃料运行状态失效。");
        return std::nullopt;
    }

    const int oldA = grid.internalA();
    const int oldB = grid.internalB();
    const int oldC = grid.internalC();
    const std::optional<InteriorCompactionResult> compaction =
        compactInteriorPlanesPreservingSourceTargetsWithMapping(grid, 0, true);
    if (!compaction.has_value())
    {
        recordStageFailure(failure, MassProductionSearchStage::Connection, "量产方案无法在集群连接前按普通模式压缩空平面。");
        return std::nullopt;
    }
    std::optional<MassProductionActivationPlan> remappedPlan =
        remapMassProductionPlan(grid, *compaction, plan);
    if (!remappedPlan.has_value())
    {
        recordStageFailure(failure, MassProductionSearchStage::Connection, "量产激活计划无法映射到压缩后的网格。");
        return std::nullopt;
    }
    plan = std::move(*remappedPlan);
    grid = compaction->grid;
    simulation = simulateMixedFuel(grid);
    throwIfCancelled(cancelRequested);
#ifndef NDEBUG
    {
        std::ostringstream detail;
        detail << "old=" << oldA << "x" << oldB << "x" << oldC
               << " new=" << grid.internalA() << "x" << grid.internalB() << "x" << grid.internalC()
               << " invalidSinks=" << (hasInvalidSinks(grid, simulation) ? 1 : 0);
        NCFR_PERF_CHECKPOINT("massProduction.compaction.preBridge", detail.str().c_str());
    }
#endif
    if (!activationSurvivesSupport(grid, request, plan, simulation) ||
        !isOverallCoolingOperatingSimulation(grid, simulation) ||
        hasInvalidSinks(grid, simulation))
    {
        recordStageFailure(failure, MassProductionSearchStage::Connection, "集群连接前压缩后激活、散热或散热器校验失败。");
        return std::nullopt;
    }
    if (isMassProductionOperating(grid, simulation))
    {
        return MassProductionCoolingCandidate{std::move(grid), std::move(simulation)};
    }

    ConductorBridgeResult bridge = connectHeatingClustersWithConductors(
        std::move(grid),
        simulation,
        &plan.protectedPositions,
        cancelRequested,
        ConductorBridgeCoolingPolicy::Overall);
#ifndef NDEBUG
    logConductorBridgeCheckpoint(
        bridge.reason.c_str(),
        bridge.grid,
        bridge.sim,
        bridge.clusterCount,
        bridge.conductorsAdded,
        ConductorBridgeCoolingPolicy::Overall);
    {
        std::ostringstream detail;
        detail << "success=" << (bridge.success ? 1 : 0)
               << " reason=" << bridge.reason
               << " conductors=" << bridge.conductorsAdded
               << " invalidSinks=" << (hasInvalidSinks(bridge.grid, bridge.sim) ? 1 : 0);
        NCFR_PERF_CHECKPOINT("massProduction.bridge.result", detail.str().c_str());
    }
#endif
    if (!bridge.success)
    {
        recordStageFailure(failure, MassProductionSearchStage::Connection, "发热集群无法通过导体全部接入外壳：" + bridge.reason);
        return std::nullopt;
    }
    if (!activationSurvivesSupport(bridge.grid, request, plan, bridge.sim))
    {
        recordStageFailure(failure, MassProductionSearchStage::Connection, "导体连接后量产激活结构或中子源目标失效。");
        return std::nullopt;
    }
    if (!isMassProductionOperating(bridge.grid, bridge.sim))
    {
        recordStageFailure(failure, MassProductionSearchStage::Connection, "导体连接后量产运行、散热或外壳连接校验失败。");
        return std::nullopt;
    }
    return MassProductionCoolingCandidate{std::move(bridge.grid), std::move(bridge.sim)};
}

OptimizationResult finalizeMassProduction(
    Grid grid,
    const BuildRequest& request,
    const MassProductionActivationPlan& plan,
    const std::atomic_bool* cancelRequested)
{
    NCFR_PERF_SCOPE(massProductionFinalizeNs);
    if (!request.massProduction.has_value())
    {
        throw std::invalid_argument("量产最终化只能用于量产模式。");
    }
    validateRequest(request);
    throwIfCancelled(cancelRequested);

    FuelSimulation simulation = simulateMixedFuel(grid);
    if (!isMassProductionOperating(grid, simulation))
    {
        throw std::runtime_error("量产结果在放置端口前不满足安全运行判定。");
    }

    const std::optional<Grid> compacted =
        compactInteriorPlanesPreservingSourceTargets(grid, 0, true);
    if (!compacted.has_value())
    {
        throw std::runtime_error("量产方案无法按普通模式压缩内部空平面。");
    }
    simulation = simulateMixedFuel(*compacted);
    if (!isMassProductionOperating(*compacted, simulation) ||
        !hasRequiredSources(*compacted, request))
    {
        throw std::runtime_error("量产方案压缩空平面后不再满足安全运行判定。");
    }
    grid = *compacted;

    addFuelCellPorts(grid, request.fuelIndices);
    throwIfCancelled(cancelRequested);
    simulation = simulateMixedFuel(grid);
#ifndef NDEBUG
    NCFR_PERF_CHECKPOINT("massProduction.finalize.postPort", simulationDetail("postPort", grid, simulation).c_str());
#endif
    if (!isFinalReactorValid(grid, request, simulation))
    {
        throw std::runtime_error("最终端口放置后量产方案不再满足安全运行判定。");
    }

    OptimizationResult result(std::move(grid), request);
    for (const MassProductionLayerActivationPlan& layer : plan.layers)
    {
        result.requiredSourceCount += static_cast<int>(layer.sourcePositions.size());
    }
    updateResultMetrics(result, simulation);
#ifndef NDEBUG
    {
        std::ostringstream detail;
        detail << "requiredSources=" << result.requiredSourceCount
               << " effectiveSources=" << result.effectiveSourceCount
               << " coolingMargin=" << result.coolingMargin
               << " disconnected=" << result.disconnectedFunctionalBlocks;
        NCFR_PERF_CHECKPOINT("massProduction.finalize.accepted", detail.str().c_str());
    }
#endif
    return result;
}

OptimizationResult optimizeMassProductionLayout(
    const BuildRequest& request,
    const std::atomic_bool* cancelRequested)
{
    if (!request.massProduction.has_value())
    {
        throw std::invalid_argument("量产生成策略需要量产规格。");
    }
    validateRequest(request);
    throwIfCancelled(cancelRequested);

#ifndef NDEBUG
    {
        const MassProductionSpec& spec = *request.massProduction;
        std::ostringstream detail;
        detail << "lengthCells=" << spec.lengthCells
               << " widthCells=" << spec.widthCells
               << " heightCells=" << spec.heightCells
               << " fuelIndices=" << request.fuelIndices.at(0) << "," << request.fuelIndices.at(1)
               << " moderatorChoices=" << request.selectedModeratorTypeIndices.size()
               << " reflectorChoices=" << request.selectedReflectorTypeIndices.size();
        NCFR_PERF_CHECKPOINT("massProduction.start", detail.str().c_str());
    }
#endif

    MassProductionSearchFailure activationFailure;
    MassProductionSearchFailure layoutFailure;
    std::optional<OptimizationResult> acceptedResult;
    const auto visitor = [&](MassProductionActivationCandidate&& candidate)
    {
        MassProductionActivationPlan plan = std::move(candidate.plan);

        std::optional<MassProductionCoolingCandidate> cooling;
        cooling = fillMassProductionCooling(std::move(candidate.grid), request, plan, cancelRequested, &layoutFailure);
        if (!cooling.has_value())
        {
            return false;
        }

        try
        {
            std::optional<MassProductionCoolingCandidate> connected =
                connectMassProductionHeatingClusters(std::move(cooling->grid), std::move(cooling->simulation), request, plan, cancelRequested, &layoutFailure);
            if (!connected.has_value())
            {
                return false;
            }
            acceptedResult = finalizeMassProduction(std::move(connected->grid), request, plan, cancelRequested);
            return true;
        }
        catch (const std::runtime_error& ex)
        {
            recordStageFailure(&layoutFailure, MassProductionSearchStage::Finalization, ex.what());
            return false;
        }
    };
    if (visitMassProductionActivationCandidates(request, visitor, cancelRequested, &activationFailure))
    {
        return std::move(*acceptedResult);
    }

    const MassProductionSearchFailure& relevantFailure =
        layoutFailure.stage == MassProductionSearchStage::None ? activationFailure : layoutFailure;
#ifndef NDEBUG
    {
        std::ostringstream detail;
        detail << "stage=" << static_cast<int>(relevantFailure.stage)
               << " layerFailure=" << static_cast<int>(relevantFailure.layerFailure)
               << " layer=" << relevantFailure.layerIndex
               << " position=" << relevantFailure.position.x << "," << relevantFailure.position.y << "," << relevantFailure.position.z
               << " reason=" << relevantFailure.reason;
        NCFR_PERF_CHECKPOINT("massProduction.exhausted", detail.str().c_str());
    }
#endif
    switch (relevantFailure.stage)
    {
    case MassProductionSearchStage::None:
    case MassProductionSearchStage::Geometry:
    case MassProductionSearchStage::FuelPlacement:
    case MassProductionSearchStage::ActivationMaterial:
    case MassProductionSearchStage::ActivationValidation:
        throw std::runtime_error(kMassProductionNoSolution);
    case MassProductionSearchStage::Cooling:
    case MassProductionSearchStage::Connection:
    case MassProductionSearchStage::Finalization:
        throw std::runtime_error(relevantFailure.reason.empty() ? "量产散热与集群连接阶段未找到可行方案。" : relevantFailure.reason);
    }
    throw std::runtime_error(kMassProductionNoSolution);
}

} // namespace ncfr::optimizer_detail
