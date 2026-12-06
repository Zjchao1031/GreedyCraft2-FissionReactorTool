#include "OptimizerConductorBridge.h"

#include "OptimizerCommon.h"
#include "OptimizerDiagnostics.h"
#include "Perf.h"

#include <algorithm>
#include <deque>
#include <functional>
#include <optional>
#include <sstream>
#include <vector>
namespace ncfr::optimizer_detail {

struct HeatingClusterInfo {
    std::vector<Pos> blocks;
};

bool bridgeCoolingAccepted(
    const FuelSimulation& sim,
    ConductorBridgeCoolingPolicy coolingPolicy) {
    if (coolingPolicy == ConductorBridgeCoolingPolicy::Overall) {
        return hasOverallCoolingMargin(sim);
    }
    return sim.minClusterMargin >= 0;
}

bool canAttemptConductorBridge(
    const Grid& grid, const FuelSimulation& sim,
    ConductorBridgeCoolingPolicy coolingPolicy) {
    const bool hasMultipleHeatingClusters =
        std::count_if(sim.clusters.begin(), sim.clusters.end(),
                      [](const ClusterStats& cluster) {
                          return cluster.rawHeating > 0;
                      }) > 1;
    const bool hasWallDisconnectedCluster =
        evaluateHeatingClusterWallConnections(grid, sim).disconnectedHeatingClusters > 0;
    return isPreCompactRunnable(sim) && hasSafeFuelFlux(grid, sim) &&
           bridgeCoolingAccepted(sim, coolingPolicy) &&
           (sim.disconnectedFunctionalBlocks != 0 ||
            hasMultipleHeatingClusters ||
            hasWallDisconnectedCluster);
}

std::vector<HeatingClusterInfo> heatingClusters(const Grid& grid, const FuelSimulation& sim) {
    std::vector<HeatingClusterInfo> clusters;
    StateVector visited(static_cast<size_t>(grid.volume()), false);
    for (int start = 0; start < grid.volume(); ++start) {
        if (visited.at(static_cast<size_t>(start)) || !sim.heatingClusterBlocks.at(static_cast<size_t>(start))) {
            continue;
        }
        HeatingClusterInfo cluster;
        bool hasHeating = false;
        std::deque<int> queue;
        queue.push_back(start);
        visited.at(static_cast<size_t>(start)) = true;
        while (!queue.empty()) {
            const int idx = queue.front();
            queue.pop_front();
            const Pos pos{idx % grid.width(), (idx / grid.width()) % grid.height(), idx / (grid.width() * grid.height())};
            cluster.blocks.push_back(pos);

            const Block& block = grid.atIndex(idx);
            if ((block.kind == BlockKind::FuelCell && sim.functionalCells.at(static_cast<size_t>(idx))) ||
                (block.kind == BlockKind::Shield && sim.functionalShields.at(static_cast<size_t>(idx))) ||
                (block.kind == BlockKind::Irradiator && sim.functionalIrradiators.at(static_cast<size_t>(idx)))) {
                hasHeating = true;
            }

            grid.forEachNeighbor6(pos, [&](const Pos& n) {
                if (!grid.isInterior(n.x, n.y, n.z)) {
                    return;
                }
                const int nIdx = grid.index(n.x, n.y, n.z);
                if (!visited.at(static_cast<size_t>(nIdx)) &&
                    sim.heatingClusterBlocks.at(static_cast<size_t>(nIdx))) {
                    visited.at(static_cast<size_t>(nIdx)) = true;
                    queue.push_back(nIdx);
                }
            });
        }
        if (hasHeating) {
            clusters.push_back(std::move(cluster));
        }
    }
    return clusters;
}

bool clusterTouchesWall(const Grid& grid, const HeatingClusterInfo& cluster) {
    for (const Pos& pos : cluster.blocks)
    {
        bool touchesWall = false;
        grid.forEachNeighbor6(pos, [&](const Pos& neighbor)
        {
            if (grid.isBoundary(neighbor.x, neighbor.y, neighbor.z) &&
                isCasingLike(grid.at(neighbor.x, neighbor.y, neighbor.z).kind))
            {
                touchesWall = true;
            }
        });
        if (touchesWall)
            return true;
    }
    return false;
}

bool isBridgeMutableBlock(const Block& block) {
    return block.kind == BlockKind::Empty || isSupportMutable(block);
}

StateVector wallAdjacentMutableMask(
    const Grid& grid,
    const StateVector& preserveMask,
    const StateVector* protectedPositions) {
    StateVector mask(static_cast<size_t>(grid.volume()), false);
    for (const Pos& pos : grid.interiorPositions())
    {
        const int idx = grid.index(pos.x, pos.y, pos.z);
        if (preserveMask.at(static_cast<size_t>(idx)) ||
            (protectedPositions != nullptr &&
             static_cast<size_t>(idx) < protectedPositions->size() &&
             protectedPositions->at(static_cast<size_t>(idx))) ||
            !isBridgeMutableBlock(grid.atIndex(idx)))
        {
            continue;
        }

        bool adjacentToWall = false;
        grid.forEachNeighbor6(pos, [&](const Pos& neighbor)
        {
            if (grid.isBoundary(neighbor.x, neighbor.y, neighbor.z) &&
                isCasingLike(grid.at(neighbor.x, neighbor.y, neighbor.z).kind))
            {
                adjacentToWall = true;
            }
        });
        if (adjacentToWall)
            mask.at(static_cast<size_t>(idx)) = true;
    }
    return mask;
}

bool canBridgeThrough(const Grid& grid, int idx, const StateVector* protectedPositions,
                      const StateVector& targetMask,
                      const StateVector* allowedPositions) {
    if (targetMask.at(static_cast<size_t>(idx))) {
        return true;
    }
    if (allowedPositions != nullptr &&
        (static_cast<size_t>(idx) >= allowedPositions->size() ||
         !allowedPositions->at(static_cast<size_t>(idx)))) {
        return false;
    }
    if (protectedPositions != nullptr && static_cast<size_t>(idx) < protectedPositions->size() &&
        protectedPositions->at(static_cast<size_t>(idx))) {
        return false;
    }
    return isBridgeMutableBlock(grid.atIndex(idx));
}

std::optional<std::vector<Pos>> shortestConductorPath(
    const Grid& grid, const std::vector<Pos>& starts, const StateVector& targetMask,
    const StateVector* protectedPositions, const std::function<bool(const Pos&)>& targetReached,
    const std::atomic_bool* cancelRequested,
    const StateVector* allowedPositions) {
    StateVector visited(static_cast<size_t>(grid.volume()), false);
    std::vector<int> previous(static_cast<size_t>(grid.volume()), -1);
    std::deque<int> queue;
    for (const Pos& start : starts) {
        if (!grid.isInterior(start.x, start.y, start.z)) {
            continue;
        }
        const int idx = grid.index(start.x, start.y, start.z);
        if (visited.at(static_cast<size_t>(idx))) {
            continue;
        }
        visited.at(static_cast<size_t>(idx)) = true;
        queue.push_back(idx);
    }

    while (!queue.empty()) {
        throwIfCancelled(cancelRequested);
        const int idx = queue.front();
        queue.pop_front();
        const Pos pos{idx % grid.width(), (idx / grid.width()) % grid.height(), idx / (grid.width() * grid.height())};
        if (targetReached(pos)) {
            std::vector<Pos> path;
            for (int cur = idx; cur >= 0; cur = previous.at(static_cast<size_t>(cur))) {
                const Pos curPos{cur % grid.width(),
                                 (cur / grid.width()) % grid.height(),
                                 cur / (grid.width() * grid.height())};
                path.push_back(curPos);
            }
            std::reverse(path.begin(), path.end());
            return path;
        }
        grid.forEachNeighbor6(pos, [&](const Pos& n) {
            if (!grid.isInterior(n.x, n.y, n.z)) {
                return;
            }
            const int nIdx = grid.index(n.x, n.y, n.z);
            if (visited.at(static_cast<size_t>(nIdx)) ||
                !canBridgeThrough(grid, nIdx, protectedPositions, targetMask, allowedPositions)) {
                return;
            }
            visited.at(static_cast<size_t>(nIdx)) = true;
            previous.at(static_cast<size_t>(nIdx)) = idx;
            queue.push_back(nIdx);
        });
    }
    return std::nullopt;
}

int placeConductorsOnPath(Grid& grid, const std::vector<Pos>& path, const StateVector& targetMask,
                          const StateVector& preserveMask) {
    int added = 0;
    for (const Pos& pos : path) {
        const int idx = grid.index(pos.x, pos.y, pos.z);
        if (targetMask.at(static_cast<size_t>(idx)) || preserveMask.at(static_cast<size_t>(idx))) {
            continue;
        }
        Block& block = grid.atIndex(idx);
        if (block.kind != BlockKind::Conductor) {
            block = {BlockKind::Conductor, -1};
            ++added;
        }
    }
    return added;
}

StateVector maskForClusterBlocks(const Grid& grid, const std::vector<HeatingClusterInfo>& clusters,
                                 const std::vector<int>& indices) {
    StateVector mask(static_cast<size_t>(grid.volume()), false);
    for (int clusterIndex : indices) {
        for (const Pos& pos : clusters.at(static_cast<size_t>(clusterIndex)).blocks) {
            mask.at(static_cast<size_t>(grid.index(pos.x, pos.y, pos.z))) = true;
        }
    }
    return mask;
}

bool bridgeStillSafe(
    const Grid& grid, const FuelSimulation& sim,
    ConductorBridgeCoolingPolicy coolingPolicy) {
    return isPreCompactRunnable(sim) && hasSafeFuelFlux(grid, sim) &&
           bridgeCoolingAccepted(sim, coolingPolicy) &&
           !hasInvalidSinks(grid, sim);
}

ConductorBridgeResult connectHeatingClustersWithConductors(Grid grid, const FuelSimulation& initialSim,
                                                           const StateVector* protectedPositions,
                                                           const std::atomic_bool* cancelRequested,
                                                           ConductorBridgeCoolingPolicy coolingPolicy,
                                                           const StateVector* allowedPositions) {
    ConductorBridgeResult result{grid, initialSim, false, false, 0, 0, ""};
    if (!canAttemptConductorBridge(grid, initialSim, coolingPolicy)) {
        result.reason = "notNeeded";
        return result;
    }

    result.attempted = true;
    std::vector<HeatingClusterInfo> clusters = heatingClusters(grid, initialSim);
    result.clusterCount = static_cast<int>(clusters.size());
    if (clusters.empty()) {
        result.reason = "noHeatingClusters";
        return result;
    }

    int mainCluster = -1;
    for (int clusterIndex = 0; clusterIndex < static_cast<int>(clusters.size()); ++clusterIndex)
    {
        if (clusterTouchesWall(grid, clusters.at(static_cast<size_t>(clusterIndex))))
        {
            mainCluster = clusterIndex;
            break;
        }
    }
    if (mainCluster < 0)
    {
        StateVector wallMask = wallAdjacentMutableMask(grid, initialSim.heatingClusterBlocks, protectedPositions);
        const auto wallPath = shortestConductorPath(
            grid,
            clusters.front().blocks,
            wallMask,
            protectedPositions,
            [&](const Pos& pos)
            {
                return wallMask.at(static_cast<size_t>(grid.index(pos.x, pos.y, pos.z)));
            },
            cancelRequested,
            allowedPositions);
        if (!wallPath.has_value())
        {
            result.reason = "wallPathMissing";
            return result;
        }

        Grid trial = grid;
        StateVector noTargetMask(static_cast<size_t>(grid.volume()), false);
        const int added = placeConductorsOnPath(trial, *wallPath, noTargetMask, initialSim.heatingClusterBlocks);
        FuelSimulation trialSim = simulateMixedFuel(trial);
        if (!bridgeStillSafe(trial, trialSim, coolingPolicy))
        {
            result.reason = "wallPathUnsafe";
            return result;
        }
        result.conductorsAdded += added;
        grid = std::move(trial);
        result.sim = std::move(trialSim);
        clusters = heatingClusters(grid, result.sim);
        for (int clusterIndex = 0; clusterIndex < static_cast<int>(clusters.size()); ++clusterIndex)
        {
            if (clusterTouchesWall(grid, clusters.at(static_cast<size_t>(clusterIndex))))
            {
                mainCluster = clusterIndex;
                break;
            }
        }
        if (mainCluster < 0)
        {
            result.reason = "wallConnectionMissing";
            return result;
        }
    }

    std::vector<int> connectedClusters{mainCluster};

    for (int clusterIndex = 0; clusterIndex < static_cast<int>(clusters.size()); ++clusterIndex) {
        throwIfCancelled(cancelRequested);
        if (clusterIndex == mainCluster) {
            continue;
        }
        StateVector targetMask = maskForClusterBlocks(grid, clusters, connectedClusters);
        const auto path = shortestConductorPath(
            grid, clusters.at(static_cast<size_t>(clusterIndex)).blocks, targetMask, protectedPositions,
            [&](const Pos& pos) {
                return targetMask.at(static_cast<size_t>(grid.index(pos.x, pos.y, pos.z)));
            }, cancelRequested,
            allowedPositions);
        if (!path.has_value()) {
            result.reason = "clusterPathMissing";
            return result;
        }
        Grid trial = grid;
        const int added = placeConductorsOnPath(trial, *path, targetMask, initialSim.heatingClusterBlocks);
        FuelSimulation trialSim = simulateMixedFuel(trial);
        if (!bridgeStillSafe(trial, trialSim, coolingPolicy)) {
            result.reason = "clusterPathUnsafe";
            return result;
        }
        result.conductorsAdded += added;
        grid = std::move(trial);
        result.sim = std::move(trialSim);
        connectedClusters.push_back(clusterIndex);
    }

    result.grid = std::move(grid);
    result.sim = simulateMixedFuel(result.grid);
    const bool operating =
        coolingPolicy == ConductorBridgeCoolingPolicy::Overall
            ? isOverallCoolingOperatingSimulation(result.grid, result.sim)
            : isSearchAccepted(result.grid, result.sim);
    const WallConnectionResult wall =
        evaluateHeatingClusterWallConnections(result.grid, result.sim);
    if (!operating)
    {
        result.reason = "finalNotAccepted";
    }
    else if (hasInvalidSinks(result.grid, result.sim))
    {
        result.reason = "invalidSinks";
    }
    else if (!wall.allConnected())
    {
        result.reason = "wallConnectionMissing";
    }
    else
    {
        result.success = true;
        result.reason = "success";
    }
    return result;
}

#ifndef NDEBUG
void logConductorBridgeCheckpoint(const char* reason, const Grid& grid, const FuelSimulation& sim,
                                  int clusterCount, int conductorsAdded,
                                  ConductorBridgeCoolingPolicy coolingPolicy) {
    std::ostringstream os;
    const WallConnectionResult wall =
        evaluateHeatingClusterWallConnections(grid, sim);
    os << "reason=" << reason
       << " grid=" << gridInteriorLabel(grid)
       << " coolingPolicy="
       << (coolingPolicy == ConductorBridgeCoolingPolicy::Overall
               ? "overall"
               : "perCluster")
       << " compatible=" << (sim.compatible ? 1 : 0)
       << " coolingMargin=" << overallCoolingMargin(sim)
       << " minMargin=" << sim.minClusterMargin
       << " disconnected=" << sim.disconnectedFunctionalBlocks
       << " invalidSinks=" << (hasInvalidSinks(grid, sim) ? 1 : 0)
       << " clusters=" << clusterCount
       << " wallDisconnected=" << wall.disconnectedHeatingClusters
       << " conductorsAdded=" << conductorsAdded
       << " rawHeating=" << sim.rawHeating
       << " cooling=" << sim.cooling;
    NCFR_PERF_CHECKPOINT("conductorBridge", os.str().c_str());
}
#endif

} // namespace ncfr::optimizer_detail
