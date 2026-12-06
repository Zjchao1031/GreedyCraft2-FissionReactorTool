#include "OptimizerMassProduction.h"

#include "Data.h"
#include "NeutronLineTraversal.h"
#include "NeutronRules.h"
#include "OptimizerCommon.h"
#include "OptimizerDirectional.h"
#include "Perf.h"
#include "Simulator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <sstream>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ncfr::optimizer_detail {
namespace {

constexpr double kMassProductionFluxEpsilon = 1e-9;
constexpr int kMassProductionFuelOffset = 3;
constexpr int kMassProductionLayerInternalHeight = 5;
constexpr std::array<int, 3> kMassProductionLayerPitches = {{5, 4, 3}};
constexpr std::array<int, 3> kMassProductionModeratorGapCandidates = {{4, 3, 2}};
constexpr std::array<Pos, 6> kNeutronDirections = {{
    {1, 0, 0},
    {-1, 0, 0},
    {0, 1, 0},
    {0, -1, 0},
    {0, 0, 1},
    {0, 0, -1},
}};

struct LinePattern
{
    double moderatorFlux = 0.0;
    std::vector<int> moderatorTypes;
};

using MassProductionLinePatterns = std::map<int, LinePattern>;

struct MassProductionEdgeUse
{
    int firstFuelIndex = -1;
    int secondFuelIndex = -1;
};

struct SourceCandidate
{
    Pos position;
    int targetFuelIndex = -1;
};

const char* massProductionLayerFailureReason(MassProductionLayerFailure failure)
{
    switch (failure)
    {
    case MassProductionLayerFailure::MissingFuel:
        return "缺少燃料或燃料种类不一致。";
    case MassProductionLayerFailure::NotRunning:
        return "存在未运行燃料。";
    case MassProductionLayerFailure::UnsafeFlux:
        return "存在超过两倍临界值的燃料。";
    case MassProductionLayerFailure::CrossLayerLink:
        return "与相邻层或独立链存在计划外中子连接。";
    case MassProductionLayerFailure::InvalidActivationMaterial:
        return "存在无效或未激活的点火材料。";
    case MassProductionLayerFailure::MissingIgnitionSource:
        return "缺少命中该层燃料的有效中子源。";
    case MassProductionLayerFailure::InvalidSourceTarget:
        return "中子源目标无效或不属于该层。";
    case MassProductionLayerFailure::IgnitionNotPropagated:
        return "点火传播未覆盖该层全部燃料。";
    case MassProductionLayerFailure::None:
        return "未找到符合约束的激活候选。";
    }
    return "存在未知的分层激活错误。";
}

void massProductionDebug(const char* message)
{
    NCFR_PERF_CHECKPOINT("massProduction.activation", message);
}

void recordActivationFailure(MassProductionSearchFailure* failure,
                             MassProductionSearchStage stage,
                             MassProductionLayerFailure layerFailure,
                             int layerIndex,
                             const Pos& position,
                             std::string reason)
{
    if (failure == nullptr)
    {
        return;
    }
    const bool hasNoFailure = failure->stage == MassProductionSearchStage::None;
    const bool reachesLaterLayer = layerIndex > failure->layerIndex;
    const bool reachesLaterStage =
        layerIndex == failure->layerIndex &&
        static_cast<int>(stage) > static_cast<int>(failure->stage);
    if (!hasNoFailure && !reachesLaterLayer && !reachesLaterStage)
    {
        return;
    }
    *failure = {stage, layerFailure, layerIndex, position, std::move(reason)};
}

bool nearlyEqual(double lhs, double rhs)
{
    return std::abs(lhs - rhs) <= kMassProductionFluxEpsilon;
}

bool samePosition(const Pos& lhs, const Pos& rhs)
{
    return lhs.x == rhs.x && lhs.y == rhs.y && lhs.z == rhs.z;
}

using ModeratorGapPatternVisitor = std::function<bool(const std::vector<int>&)>;

int gapTypeCount(unsigned int usedTypes)
{
    return static_cast<int>(usedTypes & 1U) +
           static_cast<int>((usedTypes >> 1U) & 1U) +
           static_cast<int>((usedTypes >> 2U) & 1U);
}

bool visitModeratorGapPatterns(int edgeCount, const ModeratorGapPatternVisitor& visitor)
{
    if (edgeCount <= 0)
    {
        const std::vector<int> emptyPattern;
        return visitor(emptyPattern);
    }

    std::vector<int> current;
    current.reserve(static_cast<size_t>(edgeCount));
    const int maximumTypeCount =
        std::min(edgeCount, static_cast<int>(kMassProductionModeratorGapCandidates.size()));

    // 保持原 stable_sort 的顺序：先按不同间隙种类数分组，再按反向字典序输出。
    for (int targetTypeCount = 1; targetTypeCount <= maximumTypeCount; ++targetTypeCount)
    {
        const auto appendPattern = [&](const auto& self, int remainingEdges, unsigned int usedTypes) -> bool
        {
            const int typeCount = gapTypeCount(usedTypes);
            if (typeCount > targetTypeCount || typeCount + remainingEdges < targetTypeCount)
            {
                return false;
            }
            if (remainingEdges == 0)
            {
                return visitor(current);
            }
            for (size_t typeIndex = 0U; typeIndex < kMassProductionModeratorGapCandidates.size(); ++typeIndex)
            {
                current.push_back(kMassProductionModeratorGapCandidates.at(typeIndex));
                const unsigned int nextUsedTypes = usedTypes | (1U << typeIndex);
                const bool stop = self(self, remainingEdges - 1, nextUsedTypes);
                current.pop_back();
                if (stop)
                {
                    return true;
                }
            }
            return false;
        };
        if (appendPattern(appendPattern, edgeCount, 0U))
        {
            return true;
        }
    }
    return false;
}

int gridIndexFor(const Pos& position, int width, int height)
{
    return position.x + width * (position.y + height * position.z);
}

bool isInteriorPosition(const MassProductionGeometryPlan& geometry, const Pos& position)
{
    return position.x > 0 && position.x <= geometry.internalA &&
           position.y > 0 && position.y <= geometry.internalB &&
           position.z > 0 && position.z <= geometry.internalC;
}

Pos offsetPosition(const Pos& position, int directionIndex, int distance)
{
    const Pos& direction = kNeutronDirections.at(static_cast<size_t>(directionIndex));
    return {
        position.x + direction.x * distance,
        position.y + direction.y * distance,
        position.z + direction.z * distance,
    };
}

int directionIndexBetween(const Pos& first, const Pos& second)
{
    const int dx = second.x - first.x;
    const int dy = second.y - first.y;
    const int dz = second.z - first.z;
    if (dy == 0 && dz == 0 && dx != 0)
    {
        return dx > 0 ? 0 : 1;
    }
    if (dx == 0 && dz == 0 && dy != 0)
    {
        return dy > 0 ? 2 : 3;
    }
    if (dx == 0 && dy == 0 && dz != 0)
    {
        return dz > 0 ? 4 : 5;
    }
    return -1;
}

Pos positionForIndex(const Grid& grid, int index)
{
    const int x = index % grid.width();
    const int yz = index / grid.width();
    return {x, yz % grid.height(), yz / grid.height()};
}

bool hasSafeFlux(double flux, const Fuel& fuel)
{
    return flux + kMassProductionFluxEpsilon >= fuel.criticality &&
           flux <= 2.0 * fuel.criticality + kMassProductionFluxEpsilon;
}

bool isFullyReflective(const Block& block)
{
    return block.kind == BlockKind::Reflector &&
           block.type >= 0 &&
           block.type < static_cast<int>(reflectorTypes().size()) &&
           reflectorTypes().at(static_cast<size_t>(block.type)).reflectivity >= 1.0;
}

int massProductionFuelOrdinal(const MassProductionGeometryPlan& geometry, int fuelX, int layerIndex, int fuelZ)
{
    for (size_t ordinal = 0; ordinal < geometry.fuelNodes.size(); ++ordinal)
    {
        const MassProductionFuelNode& node = geometry.fuelNodes.at(ordinal);
        if (node.fuelX == fuelX && node.layerIndex == layerIndex && node.fuelZ == fuelZ)
        {
            return static_cast<int>(ordinal);
        }
    }
    throw std::logic_error("量产几何缺少燃料节点。");
}

std::vector<int> layerFuelOrdinals(const MassProductionGeometryPlan& geometry, int layerIndex)
{
    std::vector<int> ordinals;
    for (size_t ordinal = 0; ordinal < geometry.fuelNodes.size(); ++ordinal)
    {
        if (geometry.fuelNodes.at(ordinal).layerIndex == layerIndex)
        {
            ordinals.push_back(static_cast<int>(ordinal));
        }
    }
    return ordinals;
}

bool isSingleBoundaryFace(const Grid& grid, const Pos& position)
{
    if (!grid.isBoundary(position.x, position.y, position.z))
    {
        return false;
    }

    int faces = 0;
    if (position.x == 0 || position.x == grid.width() - 1)
    {
        ++faces;
    }
    if (position.y == 0 || position.y == grid.height() - 1)
    {
        ++faces;
    }
    if (position.z == 0 || position.z == grid.depth() - 1)
    {
        ++faces;
    }
    return faces == 1;
}

int sourceTargetForPosition(const Grid& grid, const Pos& sourcePosition)
{
    if (!isSingleBoundaryFace(grid, sourcePosition) ||
        grid.at(sourcePosition.x, sourcePosition.y, sourcePosition.z).kind != BlockKind::Casing)
    {
        return -1;
    }

    int directionIndex = -1;
    if (sourcePosition.x == 0)
    {
        directionIndex = 0;
    }
    else if (sourcePosition.x == grid.width() - 1)
    {
        directionIndex = 1;
    }
    else if (sourcePosition.y == 0)
    {
        directionIndex = 2;
    }
    else if (sourcePosition.y == grid.height() - 1)
    {
        directionIndex = 3;
    }
    else if (sourcePosition.z == 0)
    {
        directionIndex = 4;
    }
    else if (sourcePosition.z == grid.depth() - 1)
    {
        directionIndex = 5;
    }

    Pos position = sourcePosition;
    while (true)
    {
        position = offsetPosition(position, directionIndex, 1);
        if (!grid.inBounds(position.x, position.y, position.z))
        {
            return -1;
        }
        const Block& block = grid.at(position.x, position.y, position.z);
        if (isFullyReflective(block))
        {
            return -1;
        }
        if (block.kind == BlockKind::FuelCell)
        {
            return grid.index(position.x, position.y, position.z);
        }
    }
    return -1;
}

std::optional<SourceCandidate> findFirstSourceTargeting(
    const Grid& grid,
    int targetFuelIndex,
    const std::set<int>& occupiedSources)
{
    constexpr std::array<int, 4> sideWallDirections = {{0, 1, 4, 5}};
    const Pos targetPosition = positionForIndex(grid, targetFuelIndex);
    for (int directionIndex : sideWallDirections)
    {
        const Pos position = sourcePositionForDirection(
            grid,
            targetPosition,
            kSourceDirections.at(static_cast<size_t>(directionIndex)));
        const int index = grid.index(position.x, position.y, position.z);
        if (!canPlaceSourceAt(grid, position) ||
            occupiedSources.find(index) != occupiedSources.end() ||
            sourceTargetForPosition(grid, position) != targetFuelIndex)
        {
            continue;
        }
        return SourceCandidate{position, targetFuelIndex};
    }
    return std::nullopt;
}

std::vector<int> sortedModeratorTypesByFlux(const BuildRequest& request)
{
    std::vector<int> types = request.selectedModeratorTypeIndices;
    std::stable_sort(types.begin(), types.end(), [](int lhs, int rhs)
    {
        const int lhsFlux = moderatorTypes().at(static_cast<size_t>(lhs)).fluxFactor;
        const int rhsFlux = moderatorTypes().at(static_cast<size_t>(rhs)).fluxFactor;
        if (lhsFlux != rhsFlux)
        {
            return lhsFlux < rhsFlux;
        }
        return lhs < rhs;
    });
    return types;
}

std::vector<int> moderatorTypesByTargetDifference(const std::vector<int>& sortedTypes, double target)
{
    std::vector<int> ordered;
    ordered.reserve(sortedTypes.size());
    const auto upper = std::lower_bound(sortedTypes.begin(), sortedTypes.end(), target, [](int type, double value)
    {
        return moderatorTypes().at(static_cast<size_t>(type)).fluxFactor < value;
    });
    int lowerIndex = static_cast<int>(upper - sortedTypes.begin()) - 1;
    int upperIndex = static_cast<int>(upper - sortedTypes.begin());
    while (lowerIndex >= 0 || upperIndex < static_cast<int>(sortedTypes.size()))
    {
        if (lowerIndex < 0)
        {
            ordered.push_back(sortedTypes.at(static_cast<size_t>(upperIndex++)));
            continue;
        }
        if (upperIndex >= static_cast<int>(sortedTypes.size()))
        {
            ordered.push_back(sortedTypes.at(static_cast<size_t>(lowerIndex--)));
            continue;
        }

        const double lowerFlux =
            moderatorTypes().at(static_cast<size_t>(sortedTypes.at(static_cast<size_t>(lowerIndex)))).fluxFactor;
        const double upperFlux =
            moderatorTypes().at(static_cast<size_t>(sortedTypes.at(static_cast<size_t>(upperIndex)))).fluxFactor;
        if (std::abs(target - lowerFlux) <= std::abs(upperFlux - target))
        {
            ordered.push_back(sortedTypes.at(static_cast<size_t>(lowerIndex--)));
        }
        else
        {
            ordered.push_back(sortedTypes.at(static_cast<size_t>(upperIndex++)));
        }
    }
    return ordered;
}

struct MassProductionFuelSelection
{
    int endpointFuelIndex = -1;
    int middleFuelIndex = -1;
};

MassProductionFuelSelection massProductionFuelSelection(const BuildRequest& request)
{
    const int firstFuelIndex = request.fuelIndices.at(0);
    const int secondFuelIndex = request.fuelIndices.at(1);
    const Fuel& firstFuel = fuels().at(static_cast<size_t>(firstFuelIndex));
    const Fuel& secondFuel = fuels().at(static_cast<size_t>(secondFuelIndex));

    if (!nearlyEqual(firstFuel.criticality, secondFuel.criticality))
    {
        return firstFuel.criticality < secondFuel.criticality
            ? MassProductionFuelSelection{firstFuelIndex, secondFuelIndex}
            : MassProductionFuelSelection{secondFuelIndex, firstFuelIndex};
    }
    if (!nearlyEqual(firstFuel.heat, secondFuel.heat))
    {
        return firstFuel.heat < secondFuel.heat
            ? MassProductionFuelSelection{secondFuelIndex, firstFuelIndex}
            : MassProductionFuelSelection{firstFuelIndex, secondFuelIndex};
    }
    return firstFuelIndex < secondFuelIndex
        ? MassProductionFuelSelection{secondFuelIndex, firstFuelIndex}
        : MassProductionFuelSelection{firstFuelIndex, secondFuelIndex};
}

int lowerHeatFuelIndex(const MassProductionFuelSelection& selection)
{
    const Fuel& endpointFuel = fuels().at(static_cast<size_t>(selection.endpointFuelIndex));
    const Fuel& middleFuel = fuels().at(static_cast<size_t>(selection.middleFuelIndex));
    if (!nearlyEqual(endpointFuel.heat, middleFuel.heat))
    {
        return endpointFuel.heat < middleFuel.heat
            ? selection.endpointFuelIndex
            : selection.middleFuelIndex;
    }
    return std::min(selection.endpointFuelIndex, selection.middleFuelIndex);
}

void assignMassProductionFuelIndices(const BuildRequest& request, MassProductionGeometryPlan& geometry)
{
    const MassProductionFuelSelection selection = massProductionFuelSelection(request);
    const int lowerHeatFuel = lowerHeatFuelIndex(selection);
    const int otherFuel = lowerHeatFuel == selection.endpointFuelIndex
        ? selection.middleFuelIndex
        : selection.endpointFuelIndex;

    std::vector<const MassProductionChainPlan*> twoFuelChains;
    for (const MassProductionChainPlan& chain : geometry.chains)
    {
        if (chain.fuelOrdinals.size() == 2U)
        {
            twoFuelChains.push_back(&chain);
        }
    }
    std::stable_sort(twoFuelChains.begin(), twoFuelChains.end(), [](const MassProductionChainPlan* lhs, const MassProductionChainPlan* rhs)
    {
        return lhs->chainIndex < rhs->chainIndex;
    });
    std::vector<int> twoFuelChainTypes(twoFuelChains.size(), lowerHeatFuel);
    for (size_t index = 1U; index < twoFuelChainTypes.size(); index += 2U)
    {
        twoFuelChainTypes.at(index) = otherFuel;
    }

    for (const MassProductionChainPlan& chain : geometry.chains)
    {
        if (chain.fuelOrdinals.size() == 2U)
        {
            const auto found = std::find(twoFuelChains.begin(), twoFuelChains.end(), &chain);
            const size_t chainOrdinal = static_cast<size_t>(std::distance(twoFuelChains.begin(), found));
            const int fuelIndex = twoFuelChainTypes.at(chainOrdinal);
            for (int ordinal : chain.fuelOrdinals)
            {
                geometry.fuelNodes.at(static_cast<size_t>(ordinal)).fuelIndex = fuelIndex;
            }
            continue;
        }
        for (size_t position = 0U; position < chain.fuelOrdinals.size(); ++position)
        {
            const bool endpoint = position == 0U || position + 1U == chain.fuelOrdinals.size();
            geometry.fuelNodes.at(static_cast<size_t>(chain.fuelOrdinals.at(position))).fuelIndex =
                endpoint ? selection.endpointFuelIndex : selection.middleFuelIndex;
        }
    }
}

void enumerateLinePatternsRecursive(const std::vector<int>& sortedModeratorTypes,
                                    int gap,
                                    std::vector<int>& current,
                                    double partialModeratorFlux,
                                    double maximumModeratorFlux,
                                    double targetPerSlot,
                                    std::map<long long, LinePattern>& patterns)
{
    const int remaining = gap - static_cast<int>(current.size());
    if (remaining <= 0)
    {
        const long long key = static_cast<long long>(std::llround(partialModeratorFlux * 1000000.0));
        const auto found = patterns.find(key);
        if (found == patterns.end())
        {
            patterns.emplace(key, LinePattern{partialModeratorFlux, current});
        }
        else if (current < found->second.moderatorTypes)
        {
            found->second.moderatorTypes = current;
        }
        return;
    }

    const int minimumFlux = moderatorTypes().at(static_cast<size_t>(sortedModeratorTypes.front())).fluxFactor;
    if (partialModeratorFlux + remaining * minimumFlux > maximumModeratorFlux + kMassProductionFluxEpsilon)
    {
        return;
    }

    const std::vector<int> orderedTypes = moderatorTypesByTargetDifference(sortedModeratorTypes, targetPerSlot);
    for (int type : orderedTypes)
    {
        const int flux = moderatorTypes().at(static_cast<size_t>(type)).fluxFactor;
        if (partialModeratorFlux + flux + (remaining - 1) * minimumFlux > maximumModeratorFlux + kMassProductionFluxEpsilon)
        {
            continue;
        }
        current.push_back(type);
        enumerateLinePatternsRecursive(sortedModeratorTypes, gap, current, partialModeratorFlux + flux, maximumModeratorFlux, targetPerSlot, patterns);
        current.pop_back();
    }
}

std::vector<LinePattern> enumerateLinePatterns(const BuildRequest& request, const std::vector<MassProductionEdgeUse>& edgeUses, int gap)
{
    double maximumModeratorFlux = std::numeric_limits<double>::max();
    double targetModeratorFlux = 0.0;
    int directionCount = 0;
    for (const MassProductionEdgeUse& use : edgeUses)
    {
        const Fuel& firstFuel = fuels().at(static_cast<size_t>(use.firstFuelIndex));
        const Fuel& secondFuel = fuels().at(static_cast<size_t>(use.secondFuelIndex));
        maximumModeratorFlux = std::min(maximumModeratorFlux, 2.0 * secondFuel.criticality - firstFuel.intrinsicFlux);
        maximumModeratorFlux = std::min(maximumModeratorFlux, 2.0 * firstFuel.criticality - secondFuel.intrinsicFlux);
        targetModeratorFlux += std::max(0.0, secondFuel.criticality - firstFuel.intrinsicFlux);
        targetModeratorFlux += std::max(0.0, firstFuel.criticality - secondFuel.intrinsicFlux);
        directionCount += 2;
    }
    if (edgeUses.empty() || maximumModeratorFlux < 0.0)
    {
        return {};
    }
    const double targetPerSlot = targetModeratorFlux / static_cast<double>(directionCount * gap);

    std::map<long long, LinePattern> byFlux;
    std::vector<int> current;
    current.reserve(static_cast<size_t>(gap));
    const std::vector<int> sortedModeratorTypes = sortedModeratorTypesByFlux(request);
    enumerateLinePatternsRecursive(sortedModeratorTypes, gap, current, 0.0, maximumModeratorFlux, targetPerSlot, byFlux);

    std::vector<LinePattern> patterns;
    patterns.reserve(byFlux.size());
    for (const auto& entry : byFlux)
    {
        patterns.push_back(entry.second);
    }
    std::stable_sort(patterns.begin(), patterns.end(), [&](const LinePattern& lhs, const LinePattern& rhs)
    {
        const auto distance = [&edgeUses](const LinePattern& pattern)
        {
            double worstDistance = 0.0;
            for (const MassProductionEdgeUse& use : edgeUses)
            {
                const Fuel& firstFuel = fuels().at(static_cast<size_t>(use.firstFuelIndex));
                const Fuel& secondFuel = fuels().at(static_cast<size_t>(use.secondFuelIndex));
                worstDistance = std::max(worstDistance, std::abs(firstFuel.intrinsicFlux + pattern.moderatorFlux - secondFuel.criticality));
                worstDistance = std::max(worstDistance, std::abs(secondFuel.intrinsicFlux + pattern.moderatorFlux - firstFuel.criticality));
            }
            return worstDistance;
        };
        const double lhsDistance = distance(lhs);
        const double rhsDistance = distance(rhs);
        if (!nearlyEqual(lhsDistance, rhsDistance))
        {
            return lhsDistance < rhsDistance;
        }
        if (!nearlyEqual(lhs.moderatorFlux, rhs.moderatorFlux))
        {
            return lhs.moderatorFlux < rhs.moderatorFlux;
        }
        return lhs.moderatorTypes < rhs.moderatorTypes;
    });
    return patterns;
}

void appendChainSegment(const MassProductionGeometryPlan& geometry,
                        const std::vector<int>& orderedOrdinals,
                        int begin,
                        int length,
                        bool mirrored,
                        int layerIndex,
                        int copyIndex,
                        int& segmentIndex,
                        std::vector<MassProductionChainPlan>& chains)
{
    MassProductionChainPlan chain;
    chain.chainIndex = static_cast<int>(chains.size());
    chain.layerIndex = layerIndex;
    chain.copyIndex = copyIndex;
    chain.segmentIndex = segmentIndex++;
    chain.mirrored = mirrored;
    if (mirrored)
    {
        for (int index = begin + length - 1; index >= begin; --index)
        {
            chain.fuelOrdinals.push_back(orderedOrdinals.at(static_cast<size_t>(index)));
        }
    }
    else
    {
        for (int index = begin; index < begin + length; ++index)
        {
            chain.fuelOrdinals.push_back(orderedOrdinals.at(static_cast<size_t>(index)));
        }
    }
    chain.rootFuelOrdinal = chain.fuelOrdinals.front();
    chain.terminalFuelOrdinal = chain.fuelOrdinals.back();
    if (chain.fuelOrdinals.size() >= 2U)
    {
        const Pos root = geometry.fuelNodes.at(static_cast<size_t>(chain.rootFuelOrdinal)).position;
        const Pos next = geometry.fuelNodes.at(static_cast<size_t>(chain.fuelOrdinals.at(1))).position;
        chain.rootDirection = directionIndexBetween(root, next);
    }
    chains.push_back(std::move(chain));
}

void appendHalfSplitChains(const MassProductionGeometryPlan& geometry,
                           const std::vector<int>& orderedOrdinals,
                           int begin,
                           int length,
                           bool mirrored,
                           int layerIndex,
                           int copyIndex,
                           int& segmentIndex,
                           std::vector<MassProductionChainPlan>& chains)
{
    if (length < 4)
    {
        appendChainSegment(geometry, orderedOrdinals, begin, length, mirrored, layerIndex, copyIndex, segmentIndex, chains);
        return;
    }

    // 仅做一层对半分割，避免继续递归产生额外的内部链段。
    const int leftLength = length / 2;
    const int rightLength = length - leftLength;
    appendChainSegment(geometry, orderedOrdinals, begin, leftLength, mirrored, layerIndex, copyIndex, segmentIndex, chains);
    appendChainSegment(geometry, orderedOrdinals, begin + leftLength, rightLength, !mirrored, layerIndex, copyIndex, segmentIndex, chains);
}

void markProtected(StateVector& protectedPositions, const Grid& grid, const Pos& position)
{
    if (grid.inBounds(position.x, position.y, position.z))
    {
        protectedPositions.at(static_cast<size_t>(grid.index(position.x, position.y, position.z))) = 1U;
    }
}

StateVector buildActivationProtectedPositions(const Grid& grid, const MassProductionActivationPlan& plan)
{
    StateVector protectedPositions(static_cast<size_t>(grid.volume()), 0U);
    for (const MassProductionFuelNode& node : plan.geometry.fuelNodes)
    {
        markProtected(protectedPositions, grid, node.position);
    }
    for (const MassProductionLayerActivationPlan& layer : plan.layers)
    {
        for (const MassProductionLinePlan& line : layer.fuelLines)
        {
            for (const Pos& position : line.moderatorPositions)
            {
                markProtected(protectedPositions, grid, position);
            }
        }
        for (const MassProductionReflectorChannel& channel : layer.reflectorChannels)
        {
            for (const Pos& position : channel.moderatorPositions)
            {
                markProtected(protectedPositions, grid, position);
            }
            markProtected(protectedPositions, grid, channel.reflectorPosition);
        }
        for (size_t index = 0; index < layer.sourcePositions.size(); ++index)
        {
            markProtected(protectedPositions, grid, layer.sourcePositions.at(index));
        }
    }
    return protectedPositions;
}

bool verticalPathIsIsolated(const Grid& grid, const Pos& fuelPosition)
{
    constexpr std::array<int, 2> directions = {-1, 1};
    for (int direction : directions)
    {
        for (int distance = 1; distance <= kNeutronReach + 1; ++distance)
        {
            const int y = fuelPosition.y + direction * distance;
            if (!grid.inBounds(fuelPosition.x, y, fuelPosition.z))
            {
                break;
            }
            const Block& block = grid.at(fuelPosition.x, y, fuelPosition.z);
            if (block.kind == BlockKind::FuelCell ||
                block.kind == BlockKind::Irradiator ||
                block.kind == BlockKind::Moderator ||
                block.kind == BlockKind::Reflector)
            {
                return false;
            }
            if (block.kind != BlockKind::Shield)
            {
                break;
            }
        }
    }
    return true;
}

bool applyLinePatternsToChain(Grid& grid,
                              const MassProductionGeometryPlan& geometry,
                              const MassProductionChainPlan& chain,
                              const MassProductionLinePatterns& edgePatterns,
                              std::vector<MassProductionLinePlan>& lines)
{
    if (chain.fuelOrdinals.empty())
    {
        return true;
    }
    const size_t edgeCount = chain.fuelOrdinals.size() - 1U;

    for (size_t edgeIndex = 0; edgeIndex < edgeCount; ++edgeIndex)
    {
        const MassProductionFuelNode& firstNode = geometry.fuelNodes.at(static_cast<size_t>(chain.fuelOrdinals.at(edgeIndex)));
        const MassProductionFuelNode& secondNode = geometry.fuelNodes.at(static_cast<size_t>(chain.fuelOrdinals.at(edgeIndex + 1U)));
        const int direction = directionIndexBetween(firstNode.position, secondNode.position);
        const int globalEdgeIndex = std::min(firstNode.fuelX, secondNode.fuelX);
        const int moderatorCount = std::abs(secondNode.position.x - firstNode.position.x) - 1;
        if (direction < 0 ||
            direction > 1 ||
            globalEdgeIndex < 0)
        {
            return false;
        }
        const auto patternIt = edgePatterns.find(globalEdgeIndex);
        if (patternIt == edgePatterns.end())
        {
            return false;
        }
        const LinePattern& pattern = patternIt->second;
        if (moderatorCount < 0 ||
            pattern.moderatorTypes.size() != static_cast<size_t>(moderatorCount))
        {
            return false;
        }

        MassProductionLinePlan line;
        line.chainIndex = chain.chainIndex;
        line.firstFuelIndex = firstNode.gridIndex;
        line.secondFuelIndex = secondNode.gridIndex;
        line.direction = direction;
        line.estimatedFlux = fuels().at(static_cast<size_t>(firstNode.fuelIndex)).intrinsicFlux +
                             pattern.moderatorFlux;
        for (size_t offset = 0; offset < pattern.moderatorTypes.size(); ++offset)
        {
            const Pos position = offsetPosition(firstNode.position, direction, static_cast<int>(offset + 1U));
            if (!isInteriorPosition(geometry, position) ||
                grid.at(position.x, position.y, position.z).kind != BlockKind::Empty)
            {
                return false;
            }
            grid.at(position.x, position.y, position.z) = {
                BlockKind::Moderator,
                pattern.moderatorTypes.at(offset),
            };
            line.moderatorPositions.push_back(position);
            line.moderatorTypes.push_back(pattern.moderatorTypes.at(offset));
        }
        lines.push_back(std::move(line));
    }
    return true;
}

bool placeFuelsForChain(Grid& grid,
                        const MassProductionGeometryPlan& geometry,
                        const MassProductionChainPlan& chain)
{
    for (int ordinal : chain.fuelOrdinals)
    {
        const MassProductionFuelNode& node = geometry.fuelNodes.at(static_cast<size_t>(ordinal));
        if (!grid.isInterior(node.position.x, node.position.y, node.position.z) ||
            grid.at(node.position.x, node.position.y, node.position.z).kind != BlockKind::Empty)
        {
            return false;
        }
        grid.at(node.position.x, node.position.y, node.position.z) = {
            BlockKind::FuelCell,
            node.fuelIndex,
        };
    }
    return true;
}

bool instantiateChainCandidate(
    const BuildRequest& request,
    const MassProductionGeometryPlan& geometry,
    const MassProductionLinePatterns& edgePatterns,
    const std::atomic_bool* cancelRequested,
    const MassProductionActivationCandidateVisitor& visitor,
    MassProductionSearchFailure* failure)
{
    const MassProductionSpec& spec = *request.massProduction;
    Grid grid = placeMassProductionFuels(request, geometry, cancelRequested);

    MassProductionActivationPlan plan;
    plan.geometry = geometry;
    plan.layers.resize(static_cast<size_t>(spec.heightCells));
    for (int layerIndex = 0; layerIndex < spec.heightCells; ++layerIndex)
    {
        MassProductionLayerActivationPlan& layerPlan = plan.layers.at(static_cast<size_t>(layerIndex));
        layerPlan.layerIndex = layerIndex;
        layerPlan.fuelY = geometry.fuelNodes.at(static_cast<size_t>(layerFuelOrdinals(geometry, layerIndex).front())).position.y;
    }
    for (const MassProductionFuelNode& node : geometry.fuelNodes)
    {
        plan.layers.at(static_cast<size_t>(node.layerIndex)).fuelIndices.push_back(node.gridIndex);
    }
    for (const MassProductionChainPlan& chain : geometry.chains)
    {
        throwIfCancelled(cancelRequested);
        MassProductionLayerActivationPlan& layerPlan = plan.layers.at(static_cast<size_t>(chain.layerIndex));
        layerPlan.chainIndices.push_back(chain.chainIndex);
        if (!applyLinePatternsToChain(grid, geometry, chain, edgePatterns, layerPlan.fuelLines))
        {
            massProductionDebug("failed to apply chain line pattern");
            recordActivationFailure(failure, MassProductionSearchStage::ActivationMaterial, MassProductionLayerFailure::InvalidActivationMaterial, chain.layerIndex, {}, "链内减速剂线无法完整放置。");
            return false;
        }
    }

    for (const MassProductionChainPlan& chain : geometry.chains)
    {
        const MassProductionFuelNode& root = geometry.fuelNodes.at(static_cast<size_t>(chain.rootFuelOrdinal));
        const Fuel& rootFuel = fuels().at(static_cast<size_t>(root.fuelIndex));
        if (rootFuel.selfPriming)
        {
            plan.layers.at(static_cast<size_t>(chain.layerIndex)).seededFuelIndices.push_back(root.gridIndex);
            continue;
        }
        MassProductionLayerActivationPlan& layerPlan = plan.layers.at(static_cast<size_t>(chain.layerIndex));
        std::set<int> usedSources;
        for (const Pos& source : layerPlan.sourcePositions)
        {
            usedSources.insert(grid.index(source.x, source.y, source.z));
        }
        const std::optional<SourceCandidate> source =
            findFirstSourceTargeting(grid, root.gridIndex, usedSources);
        if (!source.has_value())
        {
            massProductionDebug("failed to assign chain source");
            recordActivationFailure(failure, MassProductionSearchStage::ActivationMaterial, MassProductionLayerFailure::MissingIgnitionSource, chain.layerIndex, root.position, "独立链缺少可使用的中子源。");
            return false;
        }
        grid.at(source->position.x, source->position.y, source->position.z) = {BlockKind::Source, -1};
        layerPlan.sourcePositions.push_back(source->position);
        layerPlan.sourceTargetIndices.push_back(source->targetFuelIndex);
        layerPlan.seededFuelIndices.push_back(source->targetFuelIndex);
    }
    for (const MassProductionFuelNode& node : geometry.fuelNodes)
    {
        const Fuel& nodeFuel = fuels().at(static_cast<size_t>(node.fuelIndex));
        if (nodeFuel.selfPriming)
        {
            plan.layers.at(static_cast<size_t>(node.layerIndex)).seededFuelIndices.push_back(node.gridIndex);
        }
    }

    plan.protectedPositions = buildActivationProtectedPositions(grid, plan);
    std::vector<MassProductionLayerReport> reports =
        validateMassProductionActivation(grid, request, plan, cancelRequested);
    for (const MassProductionLayerReport& report : reports)
    {
        if (report.failure != MassProductionLayerFailure::None)
        {
            recordActivationFailure(failure, MassProductionSearchStage::ActivationValidation, report.failure, report.layerIndex, {}, massProductionLayerFailureReason(report.failure));
            std::ostringstream detail;
            detail << "candidateFailed layer=" << report.layerIndex
                   << " failure=" << static_cast<int>(report.failure)
                   << " running=" << report.runningFuelCells
                   << " expected=" << report.expectedFuelCells
                   << " flux=" << report.minimumFlux << ".." << report.maximumFlux;
            NCFR_PERF_CHECKPOINT("massProduction.activation", detail.str().c_str());
            return false;
        }
    }
    MassProductionActivationCandidate candidate(std::move(grid), std::move(plan), std::move(reports));
    return visitor(std::move(candidate));
}

std::vector<int> representativeChainIndices(const MassProductionGeometryPlan& geometry)
{
    std::set<std::vector<int>> keys;
    std::vector<int> representatives;
    for (const MassProductionChainPlan& chain : geometry.chains)
    {
        std::vector<int> key;
        key.reserve(chain.fuelOrdinals.size() + 2U);
        key.push_back(static_cast<int>(chain.fuelOrdinals.size()));
        key.push_back(chain.rootDirection);
        for (int ordinal : chain.fuelOrdinals)
        {
            key.push_back(geometry.fuelNodes.at(static_cast<size_t>(ordinal)).fuelIndex);
        }
        if (keys.insert(key).second)
        {
            representatives.push_back(chain.chainIndex);
        }
    }
    return representatives;
}

bool validateChainProbe(const MassProductionGeometryPlan& geometry,
                        const MassProductionChainPlan& chain,
                        const MassProductionLinePatterns& edgePatterns,
                        const std::atomic_bool* cancelRequested,
                        MassProductionSearchFailure* failure)
{
    NCFR_PERF_SCOPE(massProductionChainProbeNs);
    NCFR_PERF_COUNT(massProductionChainProbeCalls);
    throwIfCancelled(cancelRequested);
    Grid probe = makeShell(geometry.internalA, geometry.internalB, geometry.internalC);
    if (!placeFuelsForChain(probe, geometry, chain))
    {
        massProductionDebug("chain probe could not place fuels");
        recordActivationFailure(failure, MassProductionSearchStage::FuelPlacement, MassProductionLayerFailure::MissingFuel, chain.layerIndex, {}, "单链校验中无法放置全部燃料。");
        return false;
    }
    std::vector<MassProductionLinePlan> lines;
    if (!applyLinePatternsToChain(probe, geometry, chain, edgePatterns, lines))
    {
        massProductionDebug("chain probe could not apply line pattern");
        recordActivationFailure(failure, MassProductionSearchStage::ActivationMaterial, MassProductionLayerFailure::InvalidActivationMaterial, chain.layerIndex, {}, "单链校验中无法放置完整减速剂线。");
        return false;
    }

    const MassProductionFuelNode& root = geometry.fuelNodes.at(static_cast<size_t>(chain.rootFuelOrdinal));
    const Fuel& rootFuel = fuels().at(static_cast<size_t>(root.fuelIndex));
    if (!rootFuel.selfPriming)
    {
        const std::optional<SourceCandidate> source =
            findFirstSourceTargeting(probe, root.gridIndex, {});
        if (!source.has_value())
        {
            massProductionDebug("chain probe could not assign a source");
            recordActivationFailure(failure, MassProductionSearchStage::ActivationMaterial, MassProductionLayerFailure::MissingIgnitionSource, chain.layerIndex, root.position, "单链校验中没有命中根燃料的中子源。");
            return false;
        }
        probe.at(source->position.x, source->position.y, source->position.z) = {BlockKind::Source, -1};
    }

    const FuelSimulation simulation = simulateMixedFuel(probe);
    const bool passed = simulation.fuelCells == static_cast<int>(chain.fuelOrdinals.size()) &&
                        simulation.runningCells == simulation.fuelCells &&
                        hasSafeFuelFlux(probe, simulation);
    if (!passed)
    {
        recordActivationFailure(
            failure,
            MassProductionSearchStage::ActivationValidation,
            simulation.runningCells != simulation.fuelCells ? MassProductionLayerFailure::NotRunning : MassProductionLayerFailure::UnsafeFlux,
            chain.layerIndex,
            {},
            "独立链模板未通过实际模拟。");
        std::ostringstream detail;
        detail << "chainProbeFailed chain=" << chain.chainIndex
               << " length=" << chain.fuelOrdinals.size()
               << " rootDirection=" << chain.rootDirection
               << " fuelCells=" << simulation.fuelCells
               << " running=" << simulation.runningCells
               << " safe=" << hasSafeFuelFlux(probe, simulation);
        NCFR_PERF_CHECKPOINT("massProduction.activation", detail.str().c_str());
    }
    return passed;
}

bool patternsFitChainFlux(const MassProductionGeometryPlan& geometry, const MassProductionLinePatterns& patterns)
{
    std::vector<double> fluxByNode(geometry.fuelNodes.size(), 0.0);
    for (const MassProductionChainPlan& chain : geometry.chains)
    {
        for (size_t edgeIndex = 0U; edgeIndex + 1U < chain.fuelOrdinals.size(); ++edgeIndex)
        {
            const MassProductionFuelNode& firstNode =
                geometry.fuelNodes.at(static_cast<size_t>(chain.fuelOrdinals.at(edgeIndex)));
            const MassProductionFuelNode& secondNode =
                geometry.fuelNodes.at(static_cast<size_t>(chain.fuelOrdinals.at(edgeIndex + 1U)));
            const int globalEdgeIndex = std::min(firstNode.fuelX, secondNode.fuelX);
            const auto patternIt = patterns.find(globalEdgeIndex);
            if (patternIt == patterns.end())
            {
                continue;
            }
            const Fuel& firstFuel = fuels().at(static_cast<size_t>(firstNode.fuelIndex));
            const Fuel& secondFuel = fuels().at(static_cast<size_t>(secondNode.fuelIndex));
            const double firstToSecond = firstFuel.intrinsicFlux + patternIt->second.moderatorFlux;
            const double secondToFirst = secondFuel.intrinsicFlux + patternIt->second.moderatorFlux;
            fluxByNode.at(static_cast<size_t>(chain.fuelOrdinals.at(edgeIndex))) += secondToFirst;
            fluxByNode.at(static_cast<size_t>(chain.fuelOrdinals.at(edgeIndex + 1U))) += firstToSecond;
        }
    }

    for (const MassProductionChainPlan& chain : geometry.chains)
    {
        for (size_t position = 0; position < chain.fuelOrdinals.size(); ++position)
        {
            const int ordinal = chain.fuelOrdinals.at(position);
            const MassProductionFuelNode& node = geometry.fuelNodes.at(static_cast<size_t>(ordinal));
            const Fuel& nodeFuel = fuels().at(static_cast<size_t>(node.fuelIndex));
            bool allAdjacentSelected = true;
            if (position > 0U)
            {
                const MassProductionFuelNode& previous =
                    geometry.fuelNodes.at(static_cast<size_t>(chain.fuelOrdinals.at(position - 1U)));
                const int edgeIndex = std::min(node.fuelX, previous.fuelX);
                allAdjacentSelected = allAdjacentSelected && patterns.find(edgeIndex) != patterns.end();
            }
            if (position + 1U < chain.fuelOrdinals.size())
            {
                const MassProductionFuelNode& next =
                    geometry.fuelNodes.at(static_cast<size_t>(chain.fuelOrdinals.at(position + 1U)));
                const int edgeIndex = std::min(node.fuelX, next.fuelX);
                allAdjacentSelected = allAdjacentSelected && patterns.find(edgeIndex) != patterns.end();
            }
            if (fluxByNode.at(static_cast<size_t>(ordinal)) > 2.0 * nodeFuel.criticality + kMassProductionFluxEpsilon)
            {
                return false;
            }
            if (allAdjacentSelected && !hasSafeFlux(fluxByNode.at(static_cast<size_t>(ordinal)), nodeFuel))
            {
                return false;
            }
            if (position + 1U < chain.fuelOrdinals.size())
            {
                const MassProductionFuelNode& next =
                    geometry.fuelNodes.at(static_cast<size_t>(chain.fuelOrdinals.at(position + 1U)));
                const int edgeIndex = std::min(node.fuelX, next.fuelX);
                const auto patternIt = patterns.find(edgeIndex);
                if (patternIt != patterns.end())
                {
                    const Fuel& nextFuel = fuels().at(static_cast<size_t>(next.fuelIndex));
                    const double propagationFlux = nodeFuel.intrinsicFlux + patternIt->second.moderatorFlux;
                    if (propagationFlux + kMassProductionFluxEpsilon < nextFuel.criticality)
                    {
                        return false;
                    }
                }
            }
        }
    }
    return true;
}

bool searchGeometryCandidate(
    const BuildRequest& request,
    const MassProductionGeometryPlan& geometry,
    const std::atomic_bool* cancelRequested,
    const MassProductionActivationCandidateVisitor& visitor,
    MassProductionSearchFailure* failure)
{
    NCFR_PERF_SCOPE(massProductionCandidateSearchNs);
    NCFR_PERF_COUNT(massProductionCandidateSearches);
    size_t maximumChainLength = 0U;
    for (const MassProductionChainPlan& chain : geometry.chains)
    {
        maximumChainLength = std::max(maximumChainLength, chain.fuelOrdinals.size());
    }
    std::map<int, std::vector<LinePattern>> patternsByEdge;
    std::vector<int> activeEdgeIndices;
    {
        NCFR_PERF_SCOPE(massProductionNetworkBuildNs);
        NCFR_PERF_COUNT(massProductionNetworkBuilds);
        std::map<int, std::vector<MassProductionEdgeUse>> edgeUsesByIndex;
        for (const MassProductionChainPlan& chain : geometry.chains)
        {
            for (size_t edgeIndex = 0U; edgeIndex + 1U < chain.fuelOrdinals.size(); ++edgeIndex)
            {
                const MassProductionFuelNode& firstNode =
                    geometry.fuelNodes.at(static_cast<size_t>(chain.fuelOrdinals.at(edgeIndex)));
                const MassProductionFuelNode& secondNode =
                    geometry.fuelNodes.at(static_cast<size_t>(chain.fuelOrdinals.at(edgeIndex + 1U)));
                const int globalEdgeIndex = std::min(firstNode.fuelX, secondNode.fuelX);
                std::vector<MassProductionEdgeUse>& uses = edgeUsesByIndex[globalEdgeIndex];
                const MassProductionEdgeUse use{firstNode.fuelIndex, secondNode.fuelIndex};
                if (std::find_if(uses.begin(), uses.end(), [&](const MassProductionEdgeUse& existing)
                    {
                        return existing.firstFuelIndex == use.firstFuelIndex && existing.secondFuelIndex == use.secondFuelIndex;
                    }) == uses.end())
                {
                    uses.push_back(use);
                }
            }
        }
        if (edgeUsesByIndex.empty())
        {
            return instantiateChainCandidate(request, geometry, MassProductionLinePatterns{}, cancelRequested, visitor, failure);
        }

        activeEdgeIndices.reserve(edgeUsesByIndex.size());
        for (const auto& entry : edgeUsesByIndex)
        {
            const int edgeIndex = entry.first;
            if (edgeIndex < 0 || edgeIndex >= static_cast<int>(geometry.chainGapLengths.size()))
            {
                return false;
            }
            std::vector<LinePattern> patterns =
                enumerateLinePatterns(request, entry.second, geometry.chainGapLengths.at(static_cast<size_t>(edgeIndex)));
            if (patterns.empty())
            {
                recordActivationFailure(failure, MassProductionSearchStage::ActivationMaterial, MassProductionLayerFailure::IgnitionNotPropagated, -1, {}, "当前减速剂线长度没有安全组合。");
                return false;
            }
            patternsByEdge.emplace(edgeIndex, std::move(patterns));
            activeEdgeIndices.push_back(edgeIndex);
        }
        std::ostringstream detail;
        detail << "geometry chainGaps=";
        for (size_t index = 0; index < geometry.chainGapLengths.size(); ++index)
        {
            if (index > 0U)
            {
                detail << ",";
            }
            detail << geometry.chainGapLengths.at(index);
        }
        detail << " horizontalPitch=" << geometry.horizontalPitch
               << " layerWorkspace=" << geometry.internalA << "x" << geometry.internalB << "x" << geometry.internalC
               << " chains=" << geometry.chains.size()
               << " maximumChainLength=" << maximumChainLength
               << " patternsByEdge=";
        for (size_t index = 0U; index < activeEdgeIndices.size(); ++index)
        {
            if (index > 0U)
            {
                detail << ",";
            }
            detail << patternsByEdge.at(activeEdgeIndices.at(index)).size();
        }
        NCFR_PERF_CHECKPOINT("massProduction.activation", detail.str().c_str());
    }

    MassProductionLinePatterns chosen;
    const std::vector<int> representatives = representativeChainIndices(geometry);
    bool sampledChain = false;
    std::function<bool(size_t)> solve = [&](size_t edgeIndex) -> bool
    {
        throwIfCancelled(cancelRequested);
        if (edgeIndex == activeEdgeIndices.size())
        {
            for (int chainIndex : representatives)
            {
                sampledChain = true;
                if (!validateChainProbe(geometry, geometry.chains.at(static_cast<size_t>(chainIndex)), chosen, cancelRequested, failure))
                {
                    return false;
                }
            }
            return instantiateChainCandidate(request, geometry, chosen, cancelRequested, visitor, failure);
        }

        const int globalEdgeIndex = activeEdgeIndices.at(edgeIndex);
        for (const LinePattern& pattern : patternsByEdge.at(globalEdgeIndex))
        {
            chosen[globalEdgeIndex] = pattern;
            if (patternsFitChainFlux(geometry, chosen) && solve(edgeIndex + 1U))
            {
                return true;
            }
        }
        return false;
    };

    if (solve(0U))
    {
        return true;
    }
    if (!sampledChain)
    {
        recordActivationFailure(failure, MassProductionSearchStage::ActivationMaterial, MassProductionLayerFailure::UnsafeFlux, -1, {}, "链内累计通量无可行组合。");
    }
    return false;
}

} // namespace

namespace {

using MassProductionGeometryVisitor =
    std::function<bool(MassProductionGeometryPlan&&)>;

std::optional<MassProductionGeometryPlan> buildMassProductionGeometry(
    const MassProductionSpec& spec,
    const ReactorSizeLimits& maximumSize,
    const std::vector<int>& gaps,
    int horizontalPitch)
{
    const int maximumA = maximumSize.interiorA();
    const int maximumB = std::min(kMassProductionMaxInternalHeight, maximumSize.interiorB());
    const int maximumC = maximumSize.interiorC();
    int requiredA = kMassProductionFuelOffset + 1;
    for (int gap : gaps)
    {
        requiredA += gap;
    }
    requiredA += static_cast<int>(gaps.size());
    const int requiredC = 4 + (spec.widthCells - 1) * horizontalPitch;
    if (requiredA > maximumA || kMassProductionLayerInternalHeight > maximumB || requiredC > maximumC)
    {
        return std::nullopt;
    }

    MassProductionGeometryPlan geometry;
    geometry.horizontalPitch = horizontalPitch;
    geometry.verticalPitch = 0;
    geometry.internalA = maximumA;
    geometry.internalB = kMassProductionLayerInternalHeight;
    geometry.internalC = maximumC;
    geometry.chainGapLengths = gaps;

    const int width = geometry.internalA + 2;
    const int height = geometry.internalB + 2;
    std::vector<int> fuelXPositions;
    fuelXPositions.reserve(static_cast<size_t>(spec.lengthCells));
    int fuelXPosition = kMassProductionFuelOffset;
    for (int fuelX = 0; fuelX < spec.lengthCells; ++fuelX)
    {
        fuelXPositions.push_back(fuelXPosition);
        if (fuelX < static_cast<int>(gaps.size()))
        {
            fuelXPosition += gaps.at(static_cast<size_t>(fuelX)) + 1;
        }
    }
    for (int fuelZ = 0; fuelZ < spec.widthCells; ++fuelZ)
    {
        for (int fuelX = 0; fuelX < spec.lengthCells; ++fuelX)
        {
            const Pos position{
                fuelXPositions.at(static_cast<size_t>(fuelX)),
                kMassProductionFuelOffset,
                kMassProductionFuelOffset + fuelZ * horizontalPitch,
            };
            geometry.fuelNodes.push_back({
                fuelX,
                0,
                fuelZ,
                gridIndexFor(position, width, height),
                position,
                -1,
                -1,
            });
        }
    }

    int segmentIndex = 0;
    for (int fuelZ = 0; fuelZ < spec.widthCells; ++fuelZ)
    {
        std::vector<int> ordinals;
        for (int fuelX = 0; fuelX < spec.lengthCells; ++fuelX)
        {
            ordinals.push_back(massProductionFuelOrdinal(geometry, fuelX, 0, fuelZ));
        }
        appendHalfSplitChains(geometry, ordinals, 0, static_cast<int>(ordinals.size()), false, 0, fuelZ, segmentIndex, geometry.chains);
    }
    for (const MassProductionChainPlan& chain : geometry.chains)
    {
        for (size_t position = 0; position < chain.fuelOrdinals.size(); ++position)
        {
            MassProductionFuelNode& node = geometry.fuelNodes.at(static_cast<size_t>(chain.fuelOrdinals.at(position)));
            node.chainInstanceIndex = chain.chainIndex;
            node.chainPosition = static_cast<int>(position);
        }
    }

    for (const MassProductionFuelNode& node : geometry.fuelNodes)
    {
        for (int directionIndex = 0; directionIndex < static_cast<int>(kNeutronDirections.size()); ++directionIndex)
        {
            const Pos position = offsetPosition(node.position, directionIndex, 1);
            if (!isInteriorPosition(geometry, position))
            {
                continue;
            }
            geometry.coolingAccessPositions.push_back(position);
            if (kNeutronDirections.at(static_cast<size_t>(directionIndex)).y != 0)
            {
                geometry.connectionCorridorPositions.push_back(position);
            }
        }
    }
    const auto positionLess = [](const Pos& lhs, const Pos& rhs)
    {
        return std::tie(lhs.z, lhs.y, lhs.x) < std::tie(rhs.z, rhs.y, rhs.x);
    };
    std::sort(geometry.coolingAccessPositions.begin(), geometry.coolingAccessPositions.end(), positionLess);
    geometry.coolingAccessPositions.erase(
        std::unique(geometry.coolingAccessPositions.begin(), geometry.coolingAccessPositions.end(), samePosition),
        geometry.coolingAccessPositions.end());
    std::sort(geometry.connectionCorridorPositions.begin(), geometry.connectionCorridorPositions.end(), positionLess);
    geometry.connectionCorridorPositions.erase(
        std::unique(geometry.connectionCorridorPositions.begin(), geometry.connectionCorridorPositions.end(), samePosition),
        geometry.connectionCorridorPositions.end());
    return geometry;
}

bool visitMassProductionGeometries(
    const MassProductionSpec& spec,
    const ReactorSizeLimits& maximumSize,
    const std::atomic_bool* cancelRequested,
    const MassProductionGeometryVisitor& visitor)
{
    if (spec.lengthCells <= 0 || spec.widthCells <= 0 || spec.heightCells <= 0)
    {
        return false;
    }

    const int chainEdgeCount = spec.lengthCells - 1;
    const bool found = visitModeratorGapPatterns(chainEdgeCount, [&](const std::vector<int>& gaps)
    {
        for (int horizontalPitch = 5; horizontalPitch >= 3; --horizontalPitch)
        {
            throwIfCancelled(cancelRequested);
            std::optional<MassProductionGeometryPlan> geometry;
            {
                NCFR_PERF_SCOPE(massProductionGeometryEnumerationNs);
                geometry = buildMassProductionGeometry(spec, maximumSize, gaps, horizontalPitch);
            }
            if (!geometry.has_value())
            {
                continue;
            }
            NCFR_PERF_ADD(massProductionGeometryCandidates, 1);
            if (visitor(std::move(*geometry)))
            {
                return true;
            }
        }
        return false;
    });
    return found;
}

} // namespace

std::vector<MassProductionGeometryPlan> enumerateMassProductionGeometries(
    const MassProductionSpec& spec,
    const ReactorSizeLimits& maximumSize)
{
    std::vector<MassProductionGeometryPlan> geometries;
    const auto collectGeometry = [&geometries](MassProductionGeometryPlan&& geometry)
    {
        geometries.push_back(std::move(geometry));
        return false;
    };
    visitMassProductionGeometries(spec, maximumSize, nullptr, collectGeometry);
    return geometries;
}

namespace {

struct AssemblyLayerBounds
{
    Pos minimum{-1, -1, -1};
    Pos maximum{-1, -1, -1};
    bool valid = false;
};

struct AssemblyExtentTracker
{
    std::array<std::unordered_map<int, size_t>, 3> coordinateCounts;
    std::array<int, 3> minimum{0, 0, 0};
    std::array<int, 3> maximum{0, 0, 0};
    size_t count = 0;

    void insert(const Pos& position)
    {
        insertCoordinate(0, position.x);
        insertCoordinate(1, position.y);
        insertCoordinate(2, position.z);
        ++count;
    }

    void erase(const Pos& position)
    {
        eraseCoordinate(0, position.x);
        eraseCoordinate(1, position.y);
        eraseCoordinate(2, position.z);
        --count;
    }

    [[nodiscard]] AssemblyLayerBounds bounds() const
    {
        AssemblyLayerBounds result;
        if (count == 0)
        {
            return result;
        }
        result.minimum = {minimum.at(0), minimum.at(1), minimum.at(2)};
        result.maximum = {maximum.at(0), maximum.at(1), maximum.at(2)};
        result.valid = true;
        return result;
    }

private:
    void insertCoordinate(size_t axis, int value)
    {
        std::unordered_map<int, size_t>& counts = coordinateCounts.at(axis);
        if (counts.empty())
        {
            minimum.at(axis) = value;
            maximum.at(axis) = value;
        }
        else
        {
            minimum.at(axis) = std::min(minimum.at(axis), value);
            maximum.at(axis) = std::max(maximum.at(axis), value);
        }
        ++counts[value];
    }

    void eraseCoordinate(size_t axis, int value)
    {
        std::unordered_map<int, size_t>& counts = coordinateCounts.at(axis);
        const auto countIt = counts.find(value);
        if (countIt == counts.end())
        {
            return;
        }
        if (countIt->second > 1U)
        {
            --countIt->second;
            return;
        }

        const bool updateMinimum = value == minimum.at(axis);
        const bool updateMaximum = value == maximum.at(axis);
        counts.erase(countIt);
        if (counts.empty() || (!updateMinimum && !updateMaximum))
        {
            return;
        }

        bool first = true;
        for (const auto& [coordinate, coordinateCount] : counts)
        {
            (void)coordinateCount;
            if (first)
            {
                minimum.at(axis) = coordinate;
                maximum.at(axis) = coordinate;
                first = false;
                continue;
            }
            minimum.at(axis) = std::min(minimum.at(axis), coordinate);
            maximum.at(axis) = std::max(maximum.at(axis), coordinate);
        }
    }
};

struct AssemblyGridBuild
{
    Grid grid;
    std::vector<Pos> layerOrigins;
    std::vector<AssemblyLayerBounds> layerBounds;
    bool horizontalAligned = true;
    int trimmedSinks = 0;
    bool trimmedLowerLayer = false;
    int lowerTrimmedSinks = 0;
};

struct AssemblyState
{
    Grid grid;
    MassProductionActivationPlan plan;
    FuelSimulation simulation;
    std::vector<MassProductionLayerReport> reports;
    std::vector<AssemblyLayerBounds> layerBounds;
    bool horizontalAligned = true;
};

enum class AssemblyFailureKind
{
    None,
    GridBuild,
    PlanMapping,
    SourcePlacement,
    ActivationValidation,
    InvalidSinks,
    FuelCountMismatch,
};

struct AssemblyFailureInfo
{
    AssemblyFailureKind kind = AssemblyFailureKind::None;
    MassProductionLayerFailure layerFailure = MassProductionLayerFailure::None;
    int layerIndex = -1;
    int sourceRootIndex = -1;
    int expectedFuelCells = -1;
    int actualFuelCells = -1;
    int runningFuelCells = -1;
    Pos translation;
};

bool sameAssemblyBlock(const Block& lhs, const Block& rhs)
{
    return lhs.kind == rhs.kind && lhs.type == rhs.type;
}

void includeAssemblyLayerPosition(AssemblyLayerBounds& bounds, const Pos& position)
{
    if (!bounds.valid)
    {
        bounds.minimum = position;
        bounds.maximum = position;
        bounds.valid = true;
        return;
    }
    bounds.minimum.x = std::min(bounds.minimum.x, position.x);
    bounds.minimum.y = std::min(bounds.minimum.y, position.y);
    bounds.minimum.z = std::min(bounds.minimum.z, position.z);
    bounds.maximum.x = std::max(bounds.maximum.x, position.x);
    bounds.maximum.y = std::max(bounds.maximum.y, position.y);
    bounds.maximum.z = std::max(bounds.maximum.z, position.z);
}

bool assemblyLayerBoundsContainXZ(const AssemblyLayerBounds& bounds, const Pos& position)
{
    return bounds.valid &&
           position.x >= bounds.minimum.x &&
           position.x <= bounds.maximum.x &&
           position.z >= bounds.minimum.z &&
           position.z <= bounds.maximum.z;
}

std::vector<AssemblyLayerBounds> buildAssemblyLayerBounds(const Grid& layerGrid,
                                                          const std::vector<Pos>& origins,
                                                          const Grid& assembledGrid)
{
    std::vector<AssemblyLayerBounds> bounds(origins.size());
    for (size_t layerIndex = 0; layerIndex < origins.size(); ++layerIndex)
    {
        const Pos& origin = origins.at(layerIndex);
        for (const Pos& localPosition : layerGrid.interiorPositions())
        {
            const Block& localBlock = layerGrid.at(localPosition.x, localPosition.y, localPosition.z);
            if (localBlock.kind == BlockKind::Empty || localBlock.kind == BlockKind::Source)
            {
                continue;
            }
            const Pos position{
                localPosition.x + origin.x,
                localPosition.y + origin.y,
                localPosition.z + origin.z,
            };
            if (!assembledGrid.isInterior(position.x, position.y, position.z))
            {
                continue;
            }
            const Block& assembledBlock = assembledGrid.at(position.x, position.y, position.z);
            if (assembledBlock.kind == BlockKind::Empty || assembledBlock.kind == BlockKind::Source)
            {
                continue;
            }
            includeAssemblyLayerPosition(bounds.at(layerIndex), position);
        }
    }
    return bounds;
}

std::vector<std::pair<Pos, Block>> assemblyBlocks(const Grid& grid,
                                                  const Pos& translation)
{
    std::vector<std::pair<Pos, Block>> blocks;
    blocks.reserve(static_cast<size_t>(grid.internalA() * grid.internalB() * grid.internalC()));
    for (const Pos& position : grid.interiorPositions())
    {
        const Block& block = grid.at(position.x, position.y, position.z);
        if (block.kind == BlockKind::Empty || block.kind == BlockKind::Source)
        {
            continue;
        }
        blocks.push_back({
            {position.x + translation.x, position.y + translation.y, position.z + translation.z},
            block,
        });
    }
    return blocks;
}

std::optional<AssemblyGridBuild> appendAssemblyLayer(
    const Grid& currentGrid,
    const std::vector<Pos>& currentOrigins,
    const std::vector<AssemblyLayerBounds>& currentLayerBounds,
    const Grid& layerGrid,
    const Pos& layerTranslation,
    bool allowLowerLayerSinkTrim,
    const ReactorSizeLimits& maximumSize)
{
    NCFR_PERF_SCOPE(massProductionAssemblyGridBuildNs);
    NCFR_PERF_COUNT(massProductionAssemblyGridBuildCalls);
    using BlockKey = std::tuple<int, int, int>;
    struct MergedAssemblyBlock
    {
        Pos position;
        Block block;
        bool fromLayer = false;
    };
    std::map<BlockKey, MergedAssemblyBlock> merged;
    int trimmedSinks = 0;
    int lowerTrimmedSinks = 0;
    bool trimmedLowerLayer = false;
    std::vector<std::pair<Pos, Block>> currentBlocks;
    std::vector<std::pair<Pos, Block>> layerBlocks;
    std::vector<std::pair<Pos, Block>> localLayerBlocks;
    {
        NCFR_PERF_SCOPE(massProductionAssemblyGridGatherNs);
        currentBlocks = assemblyBlocks(currentGrid, {});
        layerBlocks = assemblyBlocks(layerGrid, layerTranslation);
        localLayerBlocks = assemblyBlocks(layerGrid, {});
    }
    std::unordered_set<int> localLayerPositionIndices;
    localLayerPositionIndices.reserve(localLayerBlocks.size());
    for (const auto& [localPosition, block] : localLayerBlocks)
    {
        (void)block;
        localLayerPositionIndices.insert(layerGrid.index(localPosition.x, localPosition.y, localPosition.z));
    }
    const auto hasLocalLayerBlock = [&](const Pos& localPosition)
    {
        return layerGrid.isInterior(localPosition.x, localPosition.y, localPosition.z) &&
               localLayerPositionIndices.find(layerGrid.index(localPosition.x, localPosition.y, localPosition.z)) != localLayerPositionIndices.end();
    };
    if (currentLayerBounds.size() != currentOrigins.size())
    {
        return std::nullopt;
    }
    const auto sinkAtLayerYBoundary = [](const Pos& position, const std::vector<AssemblyLayerBounds>& bounds)
    {
        for (const AssemblyLayerBounds& layerBounds : bounds)
        {
            if (assemblyLayerBoundsContainXZ(layerBounds, position) &&
                (position.y == layerBounds.minimum.y || position.y == layerBounds.maximum.y))
            {
                return true;
            }
        }
        return false;
    };
    {
        NCFR_PERF_SCOPE(massProductionAssemblyGridTrimNs);
        if (allowLowerLayerSinkTrim)
        {
            const size_t previousSize = currentBlocks.size();
            currentBlocks.erase(
                std::remove_if(currentBlocks.begin(), currentBlocks.end(), [&](const std::pair<Pos, Block>& entry)
                {
                    return entry.second.kind == BlockKind::Sink &&
                           sinkAtLayerYBoundary(entry.first, currentLayerBounds);
                }),
                currentBlocks.end());
            const int removed = static_cast<int>(previousSize - currentBlocks.size());
            if (removed > 0)
            {
                trimmedSinks += removed;
                lowerTrimmedSinks += removed;
                trimmedLowerLayer = true;
            }
        }
    }
    const auto mergeBlock = [&](const Pos& position, const Block& block, bool fromLayer)
    {
        const BlockKey key{position.x, position.y, position.z};
        const auto inserted = merged.emplace(key, MergedAssemblyBlock{position, block, fromLayer});
        if (inserted.second)
        {
            return true;
        }

        MergedAssemblyBlock& existing = inserted.first->second;
        if (sameAssemblyBlock(existing.block, block))
        {
            return true;
        }
        if (existing.block.kind == BlockKind::FuelCell ||
            block.kind == BlockKind::FuelCell)
        {
            return false;
        }
        if (allowLowerLayerSinkTrim && existing.block.kind == BlockKind::Sink)
        {
            if (!existing.fromLayer)
            {
                trimmedLowerLayer = true;
                ++lowerTrimmedSinks;
            }
            existing = MergedAssemblyBlock{position, block, fromLayer};
            ++trimmedSinks;
            return true;
        }
        if (block.kind == BlockKind::Sink)
        {
            ++trimmedSinks;
            return true;
        }
        if (existing.block.kind == BlockKind::Sink)
        {
            if (!existing.fromLayer)
            {
                trimmedLowerLayer = true;
                ++lowerTrimmedSinks;
            }
            existing = MergedAssemblyBlock{position, block, fromLayer};
            ++trimmedSinks;
            return true;
        }
        return false;
    };

    {
        NCFR_PERF_SCOPE(massProductionAssemblyGridMergeNs);
        for (const auto& [position, block] : currentBlocks)
        {
            if (!mergeBlock(position, block, false))
            {
                return std::nullopt;
            }
        }
        for (const auto& [position, block] : layerBlocks)
        {
            if (!mergeBlock(position, block, true))
            {
                return std::nullopt;
            }
        }
    }
    if (merged.empty())
    {
        return std::nullopt;
    }
    AssemblyExtentTracker mergedExtent;
    std::vector<AssemblyExtentTracker> layerExtents(currentOrigins.size());
    AssemblyExtentTracker incomingExtent;
    std::vector<AssemblyLayerBounds> layerBounds;
    AssemblyLayerBounds incomingBounds;
    {
        NCFR_PERF_SCOPE(massProductionAssemblyGridTrimNs);
        for (const auto& [key, entry] : merged)
        {
            (void)key;
            mergedExtent.insert(entry.position);
        }
        for (size_t layerIndex = 0; layerIndex < currentOrigins.size(); ++layerIndex)
        {
            const Pos& origin = currentOrigins.at(layerIndex);
            for (const auto& [localPosition, block] : localLayerBlocks)
            {
                (void)block;
                const Pos position{
                    localPosition.x + origin.x,
                    localPosition.y + origin.y,
                    localPosition.z + origin.z,
                };
                const BlockKey key{position.x, position.y, position.z};
                if (merged.find(key) != merged.end())
                {
                    layerExtents.at(layerIndex).insert(position);
                }
            }
        }
        for (const auto& [localPosition, block] : localLayerBlocks)
        {
            (void)block;
            const Pos position{
                localPosition.x + layerTranslation.x,
                localPosition.y + layerTranslation.y,
                localPosition.z + layerTranslation.z,
            };
            const BlockKey key{position.x, position.y, position.z};
            if (merged.find(key) != merged.end())
            {
                incomingExtent.insert(position);
            }
        }
        layerBounds.reserve(layerExtents.size());
        for (const AssemblyExtentTracker& extent : layerExtents)
        {
            layerBounds.push_back(extent.bounds());
        }
        incomingBounds = incomingExtent.bounds();
    }

    const auto bounds = [&]()
    {
        return mergedExtent.bounds();
    };
    const auto fits = [&]()
    {
        const AssemblyLayerBounds range = bounds();
        const int maximumB = std::min(kMassProductionMaxInternalHeight, maximumSize.interiorB());
        return range.maximum.x - range.minimum.x + 3 <= maximumSize.interiorA() &&
               range.maximum.y - range.minimum.y + 3 <= maximumB &&
               range.maximum.z - range.minimum.z + 3 <= maximumSize.interiorC();
    };
    {
        NCFR_PERF_SCOPE(massProductionAssemblyGridTrimNs);
        while (!merged.empty() && !fits())
        {
            const AssemblyLayerBounds range = bounds();
            std::optional<BlockKey> removable;
            for (const auto& [key, entry] : merged)
            {
                if (entry.block.kind != BlockKind::Sink)
                {
                    continue;
                }
                const bool atIncomingYBoundary =
                    assemblyLayerBoundsContainXZ(incomingBounds, entry.position) &&
                    (entry.position.y == incomingBounds.minimum.y ||
                     entry.position.y == incomingBounds.maximum.y);
                const bool atLayerYBoundary =
                    atIncomingYBoundary ||
                    sinkAtLayerYBoundary(entry.position, layerBounds);
                if (atLayerYBoundary)
                {
                    removable = key;
                    break;
                }
            }
            if (!removable.has_value())
            {
                for (const auto& [key, entry] : merged)
                {
                    if (entry.block.kind != BlockKind::Sink)
                    {
                        continue;
                    }
                    const bool trimsX =
                        range.maximum.x - range.minimum.x + 3 > maximumSize.interiorA() &&
                        (entry.position.x == range.minimum.x || entry.position.x == range.maximum.x);
                    const bool trimsY =
                        range.maximum.y - range.minimum.y + 3 > std::min(kMassProductionMaxInternalHeight, maximumSize.interiorB()) &&
                        (entry.position.y == range.minimum.y || entry.position.y == range.maximum.y);
                    const bool trimsZ =
                        range.maximum.z - range.minimum.z + 3 > maximumSize.interiorC() &&
                        (entry.position.z == range.minimum.z || entry.position.z == range.maximum.z);
                    if (trimsX || trimsY || trimsZ)
                    {
                        removable = key;
                        break;
                    }
                }
            }
            if (!removable.has_value())
            {
                return std::nullopt;
            }
            const auto removableIt = merged.find(*removable);
            const Pos removedPosition = removableIt->second.position;
            if (!removableIt->second.fromLayer)
            {
                trimmedLowerLayer = true;
                ++lowerTrimmedSinks;
            }
            merged.erase(removableIt);
            mergedExtent.erase(removedPosition);
            for (size_t layerIndex = 0; layerIndex < currentOrigins.size(); ++layerIndex)
            {
                const Pos& origin = currentOrigins.at(layerIndex);
                const Pos localPosition{
                    removedPosition.x - origin.x,
                    removedPosition.y - origin.y,
                    removedPosition.z - origin.z,
                };
                if (hasLocalLayerBlock(localPosition))
                {
                    layerExtents.at(layerIndex).erase(removedPosition);
                    layerBounds.at(layerIndex) = layerExtents.at(layerIndex).bounds();
                }
            }
            const Pos incomingLocalPosition{
                removedPosition.x - layerTranslation.x,
                removedPosition.y - layerTranslation.y,
                removedPosition.z - layerTranslation.z,
            };
            if (hasLocalLayerBlock(incomingLocalPosition))
            {
                incomingExtent.erase(removedPosition);
                incomingBounds = incomingExtent.bounds();
            }
            ++trimmedSinks;
        }
    }
    if (merged.empty())
    {
        return std::nullopt;
    }

    constexpr int kAssemblyPadding = 1;
    const AssemblyLayerBounds range = bounds();
    const int minX = range.minimum.x - kAssemblyPadding;
    const int minY = range.minimum.y - kAssemblyPadding;
    const int minZ = range.minimum.z - kAssemblyPadding;
    const int internalA = range.maximum.x - range.minimum.x + 1 + 2 * kAssemblyPadding;
    const int internalB = range.maximum.y - range.minimum.y + 1 + 2 * kAssemblyPadding;
    const int internalC = range.maximum.z - range.minimum.z + 1 + 2 * kAssemblyPadding;
    if (internalA <= 0 || internalA > maximumSize.interiorA() ||
        internalB <= 0 || internalB > std::min(kMassProductionMaxInternalHeight, maximumSize.interiorB()) ||
        internalC <= 0 || internalC > maximumSize.interiorC())
    {
        return std::nullopt;
    }

    const Pos shift{1 - minX, 1 - minY, 1 - minZ};
    Grid grid = [&]()
    {
        NCFR_PERF_SCOPE(massProductionAssemblyGridMaterializeNs);
        Grid materialized = makeShell(internalA, internalB, internalC);
        for (const auto& [key, entry] : merged)
        {
            (void)key;
            materialized.at(
                entry.position.x + shift.x,
                entry.position.y + shift.y,
                entry.position.z + shift.z) = entry.block;
        }
        return materialized;
    }();

    std::vector<Pos> origins = currentOrigins;
    for (Pos& origin : origins)
    {
        origin.x += shift.x;
        origin.y += shift.y;
        origin.z += shift.z;
    }
    layerBounds.push_back(incomingBounds);
    for (AssemblyLayerBounds& layerBoundsEntry : layerBounds)
    {
        if (!layerBoundsEntry.valid)
        {
            continue;
        }
        layerBoundsEntry.minimum.x += shift.x;
        layerBoundsEntry.minimum.y += shift.y;
        layerBoundsEntry.minimum.z += shift.z;
        layerBoundsEntry.maximum.x += shift.x;
        layerBoundsEntry.maximum.y += shift.y;
        layerBoundsEntry.maximum.z += shift.z;
    }
    const Pos nextOrigin{
        layerTranslation.x + shift.x,
        layerTranslation.y + shift.y,
        layerTranslation.z + shift.z,
    };
    const bool horizontalAligned =
        !origins.empty() &&
        origins.back().x == nextOrigin.x &&
        origins.back().z == nextOrigin.z;
    origins.push_back(nextOrigin);
    if (trimmedSinks > 0)
    {
        NCFR_PERF_COUNT(massProductionAssemblySinkTrimFallbacks);
        NCFR_PERF_ADD(massProductionAssemblyTrimmedSinks, trimmedSinks);
        if (trimmedLowerLayer)
        {
            NCFR_PERF_COUNT(massProductionAssemblyLowerTrimFallbacks);
            NCFR_PERF_ADD(massProductionAssemblyLowerTrimmedSinks, lowerTrimmedSinks);
        }
    }
    return AssemblyGridBuild{
        std::move(grid),
        std::move(origins),
        std::move(layerBounds),
        horizontalAligned,
        trimmedSinks,
        trimmedLowerLayer,
        lowerTrimmedSinks,
    };
}

std::optional<MassProductionActivationPlan> buildAssembledPlan(
    const BuildRequest& request,
    const Grid& layerGrid,
    const MassProductionActivationPlan& layerPlan,
    const std::vector<Pos>& origins,
    const Grid& assembledGrid)
{
    if (!request.massProduction.has_value() || layerPlan.layers.empty())
    {
        return std::nullopt;
    }
    const MassProductionSpec& spec = *request.massProduction;
    if (origins.size() != static_cast<size_t>(spec.heightCells))
    {
        return std::nullopt;
    }

    MassProductionActivationPlan plan;
    plan.geometry = layerPlan.geometry;
    plan.geometry.fuelNodes.clear();
    plan.geometry.chains.clear();
    plan.geometry.coolingAccessPositions.clear();
    plan.geometry.connectionCorridorPositions.clear();
    plan.geometry.internalA = assembledGrid.internalA();
    plan.geometry.internalB = assembledGrid.internalB();
    plan.geometry.internalC = assembledGrid.internalC();
    plan.geometry.verticalPitch = 0;
    plan.layers.resize(origins.size());
    plan.layerOrigins = origins;

    int nextChainIndex = 0;
    for (size_t layerOrdinal = 0; layerOrdinal < origins.size(); ++layerOrdinal)
    {
        const Pos& origin = origins.at(layerOrdinal);
        std::vector<int> indexMap(static_cast<size_t>(layerGrid.volume()), -1);
        for (const Pos& position : layerGrid.interiorPositions())
        {
            const Pos mapped{
                position.x + origin.x,
                position.y + origin.y,
                position.z + origin.z,
            };
            if (!assembledGrid.isInterior(mapped.x, mapped.y, mapped.z))
            {
                continue;
            }
            indexMap.at(static_cast<size_t>(layerGrid.index(position.x, position.y, position.z))) =
                assembledGrid.index(mapped.x, mapped.y, mapped.z);
        }
        const auto mapIndex = [&indexMap](int index) -> int
        {
            if (index < 0 || index >= static_cast<int>(indexMap.size()))
            {
                return -1;
            }
            return indexMap.at(static_cast<size_t>(index));
        };

        const int ordinalBase = static_cast<int>(plan.geometry.fuelNodes.size());
        for (const MassProductionFuelNode& sourceNode : layerPlan.geometry.fuelNodes)
        {
            MassProductionFuelNode node = sourceNode;
            node.layerIndex = static_cast<int>(layerOrdinal);
            node.position.x += origin.x;
            node.position.y += origin.y;
            node.position.z += origin.z;
            if (!assembledGrid.isInterior(node.position.x, node.position.y, node.position.z))
            {
                return std::nullopt;
            }
            node.gridIndex = assembledGrid.index(node.position.x, node.position.y, node.position.z);
            plan.geometry.fuelNodes.push_back(node);
        }

        std::map<int, int> chainIndexMap;
        for (MassProductionChainPlan sourceChain : layerPlan.geometry.chains)
        {
            const int sourceChainIndex = sourceChain.chainIndex;
            sourceChain.layerIndex = static_cast<int>(layerOrdinal);
            sourceChain.chainIndex = nextChainIndex++;
            for (int& ordinal : sourceChain.fuelOrdinals)
            {
                ordinal += ordinalBase;
            }
            if (sourceChain.rootFuelOrdinal >= 0)
            {
                sourceChain.rootFuelOrdinal += ordinalBase;
            }
            if (sourceChain.terminalFuelOrdinal >= 0)
            {
                sourceChain.terminalFuelOrdinal += ordinalBase;
            }
            chainIndexMap.emplace(sourceChainIndex, sourceChain.chainIndex);
            plan.geometry.chains.push_back(std::move(sourceChain));
        }

        const MassProductionLayerActivationPlan& sourceLayer = layerPlan.layers.front();
        MassProductionLayerActivationPlan& layer = plan.layers.at(layerOrdinal);
        layer.layerIndex = static_cast<int>(layerOrdinal);
        for (int chainIndex : sourceLayer.chainIndices)
        {
            const auto mapped = chainIndexMap.find(chainIndex);
            if (mapped != chainIndexMap.end())
            {
                layer.chainIndices.push_back(mapped->second);
            }
        }
        for (int index : sourceLayer.fuelIndices)
        {
            const int mapped = mapIndex(index);
            if (mapped < 0)
            {
                return std::nullopt;
            }
            layer.fuelIndices.push_back(mapped);
        }
        if (!layer.fuelIndices.empty())
        {
            layer.fuelY = positionForIndex(assembledGrid, layer.fuelIndices.front()).y;
        }

        for (MassProductionLinePlan sourceLine : sourceLayer.fuelLines)
        {
            MassProductionLinePlan line = sourceLine;
            line.firstFuelIndex = mapIndex(line.firstFuelIndex);
            line.secondFuelIndex = mapIndex(line.secondFuelIndex);
            if (line.firstFuelIndex < 0 || line.secondFuelIndex < 0)
            {
                return std::nullopt;
            }
            for (Pos& position : line.moderatorPositions)
            {
                position.x += origin.x;
                position.y += origin.y;
                position.z += origin.z;
            }
            layer.fuelLines.push_back(std::move(line));
        }
        for (MassProductionReflectorChannel sourceChannel : sourceLayer.reflectorChannels)
        {
            MassProductionReflectorChannel channel = sourceChannel;
            channel.fuelIndex = mapIndex(channel.fuelIndex);
            if (channel.fuelIndex < 0)
            {
                return std::nullopt;
            }
            for (Pos& position : channel.moderatorPositions)
            {
                position.x += origin.x;
                position.y += origin.y;
                position.z += origin.z;
            }
            channel.reflectorPosition.x += origin.x;
            channel.reflectorPosition.y += origin.y;
            channel.reflectorPosition.z += origin.z;
            layer.reflectorChannels.push_back(std::move(channel));
        }
        for (int index : sourceLayer.sourceTargetIndices)
        {
            const int mapped = mapIndex(index);
            if (mapped < 0)
            {
                return std::nullopt;
            }
            layer.sourceTargetIndices.push_back(mapped);
        }
        for (int index : sourceLayer.seededFuelIndices)
        {
            const int mapped = mapIndex(index);
            if (mapped < 0)
            {
                return std::nullopt;
            }
            layer.seededFuelIndices.push_back(mapped);
        }
    }

    for (const Pos& sourcePosition : layerPlan.geometry.coolingAccessPositions)
    {
        for (size_t layerOrdinal = 0; layerOrdinal < origins.size(); ++layerOrdinal)
        {
            const Pos masked{
                sourcePosition.x + origins.at(layerOrdinal).x,
                sourcePosition.y + origins.at(layerOrdinal).y,
                sourcePosition.z + origins.at(layerOrdinal).z,
            };
            if (assembledGrid.isInterior(masked.x, masked.y, masked.z))
            {
                plan.geometry.coolingAccessPositions.push_back(masked);
            }
        }
    }
    for (const Pos& sourcePosition : layerPlan.geometry.connectionCorridorPositions)
    {
        for (size_t layerOrdinal = 0; layerOrdinal < origins.size(); ++layerOrdinal)
        {
            const Pos masked{
                sourcePosition.x + origins.at(layerOrdinal).x,
                sourcePosition.y + origins.at(layerOrdinal).y,
                sourcePosition.z + origins.at(layerOrdinal).z,
            };
            if (assembledGrid.isInterior(masked.x, masked.y, masked.z))
            {
                plan.geometry.connectionCorridorPositions.push_back(masked);
            }
        }
    }
    const auto positionLess = [](const Pos& lhs, const Pos& rhs)
    {
        return std::tie(lhs.z, lhs.y, lhs.x) < std::tie(rhs.z, rhs.y, rhs.x);
    };
    std::sort(plan.geometry.coolingAccessPositions.begin(), plan.geometry.coolingAccessPositions.end(), positionLess);
    plan.geometry.coolingAccessPositions.erase(
        std::unique(plan.geometry.coolingAccessPositions.begin(), plan.geometry.coolingAccessPositions.end(), samePosition),
        plan.geometry.coolingAccessPositions.end());
    std::sort(plan.geometry.connectionCorridorPositions.begin(), plan.geometry.connectionCorridorPositions.end(), positionLess);
    plan.geometry.connectionCorridorPositions.erase(
        std::unique(plan.geometry.connectionCorridorPositions.begin(), plan.geometry.connectionCorridorPositions.end(), samePosition),
        plan.geometry.connectionCorridorPositions.end());
    if (plan.layers.size() >= 2U)
    {
        plan.geometry.verticalPitch = plan.layers.at(1).fuelY - plan.layers.at(0).fuelY;
    }
    return plan;
}

bool placeAssembledSources(Grid& grid,
                           const BuildRequest&,
                           MassProductionActivationPlan& plan,
                           int* failedRootIndex = nullptr)
{
    for (int z = 0; z < grid.depth(); ++z)
    {
        for (int y = 0; y < grid.height(); ++y)
        {
            for (int x = 0; x < grid.width(); ++x)
            {
                Block& block = grid.at(x, y, z);
                if (block.kind == BlockKind::Source)
                {
                    block = grid.isBoundary(x, y, z)
                        ? Block{BlockKind::Casing, -1}
                        : Block{BlockKind::Empty, -1};
                }
            }
        }
    }
    for (MassProductionLayerActivationPlan& layer : plan.layers)
    {
        const std::vector<int> roots = layer.sourceTargetIndices;
        layer.sourcePositions.clear();
        layer.sourceTargetIndices.clear();
        layer.seededFuelIndices.clear();
        for (const MassProductionFuelNode& node : plan.geometry.fuelNodes)
        {
            if (node.layerIndex != layer.layerIndex)
            {
                continue;
            }
            if (fuels().at(static_cast<size_t>(node.fuelIndex)).selfPriming)
            {
                layer.seededFuelIndices.push_back(node.gridIndex);
            }
        }

        std::set<int> usedSources;
        for (const Pos& source : layer.sourcePositions)
        {
            usedSources.insert(grid.index(source.x, source.y, source.z));
        }
        for (int root : roots)
        {
            const std::optional<SourceCandidate> source =
                findFirstSourceTargeting(grid, root, usedSources);
            if (!source.has_value())
            {
                if (failedRootIndex != nullptr)
                {
                    *failedRootIndex = root;
                }
                return false;
            }
            grid.at(source->position.x, source->position.y, source->position.z) = {BlockKind::Source, -1};
            usedSources.insert(grid.index(source->position.x, source->position.y, source->position.z));
            layer.sourcePositions.push_back(source->position);
            layer.sourceTargetIndices.push_back(source->targetFuelIndex);
            layer.seededFuelIndices.push_back(source->targetFuelIndex);
        }
    }
    return true;
}

bool pruneInvalidAssemblySinks(Grid& grid, FuelSimulation& simulation, int* removedSinkCount)
{
    constexpr int kMaxPrunePasses = 24;
    int totalRemoved = 0;
    for (int pass = 0; pass < kMaxPrunePasses; ++pass)
    {
        if (!hasInvalidSinks(grid, simulation))
        {
            if (removedSinkCount != nullptr)
            {
                *removedSinkCount = totalRemoved;
            }
            return true;
        }

        int removedThisPass = 0;
        for (const Pos& position : grid.interiorPositions())
        {
            Block& block = grid.at(position.x, position.y, position.z);
            const int index = grid.index(position.x, position.y, position.z);
            if (block.kind == BlockKind::Sink &&
                !simulation.validSinks.at(static_cast<size_t>(index)))
            {
                block = {BlockKind::Empty, -1};
                ++removedThisPass;
            }
        }
        if (removedThisPass == 0)
        {
            break;
        }
        totalRemoved += removedThisPass;
        simulation = simulateMixedFuel(grid);
    }
    if (removedSinkCount != nullptr)
    {
        *removedSinkCount = totalRemoved;
    }
    return !hasInvalidSinks(grid, simulation);
}

std::optional<AssemblyState> evaluateAssemblyGrid(
    Grid grid,
    const BuildRequest& request,
    const Grid& layerGrid,
    const MassProductionActivationPlan& layerPlan,
    const std::vector<Pos>& origins,
    bool horizontalAligned,
    const std::atomic_bool* cancelRequested,
    AssemblyFailureInfo* failureInfo = nullptr)
{
    NCFR_PERF_SCOPE(massProductionAssemblyEvaluateNs);
    NCFR_PERF_COUNT(massProductionAssemblyEvaluateCalls);
    throwIfCancelled(cancelRequested);
    BuildRequest partialRequest = request;
    partialRequest.massProduction = MassProductionSpec{
        request.massProduction->lengthCells,
        request.massProduction->widthCells,
        static_cast<int>(origins.size()),
    };
    std::optional<MassProductionActivationPlan> plan =
        buildAssembledPlan(partialRequest, layerGrid, layerPlan, origins, grid);
    if (!plan.has_value())
    {
        if (failureInfo != nullptr)
        {
            failureInfo->kind = AssemblyFailureKind::PlanMapping;
        }
        return std::nullopt;
    }
    int failedRootIndex = -1;
    if (!placeAssembledSources(grid, partialRequest, *plan, &failedRootIndex))
    {
        if (failureInfo != nullptr)
        {
            failureInfo->kind = AssemblyFailureKind::SourcePlacement;
            failureInfo->sourceRootIndex = failedRootIndex;
        }
        return std::nullopt;
    }
    FuelSimulation simulation = simulateMixedFuel(grid);
    int prunedInvalidSinks = 0;
    if (!pruneInvalidAssemblySinks(grid, simulation, &prunedInvalidSinks))
    {
        if (failureInfo != nullptr)
        {
            failureInfo->kind = AssemblyFailureKind::InvalidSinks;
        }
        return std::nullopt;
    }
#ifndef NDEBUG
    if (prunedInvalidSinks > 0)
    {
        std::ostringstream detail;
        detail << "layers=" << origins.size()
               << " prunedInvalidSinks=" << prunedInvalidSinks
               << " grid=" << grid.internalA() << "x" << grid.internalB() << "x" << grid.internalC();
        NCFR_PERF_CHECKPOINT("massProduction.layerAssembly.invalidSinkPrune", detail.str().c_str());
    }
#endif
    plan->protectedPositions = buildActivationProtectedPositions(grid, *plan);
    std::vector<MassProductionLayerReport> reports =
        validateMassProductionActivation(grid, partialRequest, *plan, cancelRequested);
    for (const MassProductionLayerReport& report : reports)
    {
        if (report.failure != MassProductionLayerFailure::None)
        {
            if (failureInfo != nullptr)
            {
                failureInfo->kind = AssemblyFailureKind::ActivationValidation;
                failureInfo->layerFailure = report.failure;
                failureInfo->layerIndex = report.layerIndex;
            }
            return std::nullopt;
        }
    }
    if (simulation.runningCells != simulation.fuelCells ||
        simulation.fuelCells != partialRequest.massProduction->cellCount())
    {
        if (failureInfo != nullptr)
        {
            failureInfo->kind = AssemblyFailureKind::FuelCountMismatch;
            failureInfo->expectedFuelCells = partialRequest.massProduction->cellCount();
            failureInfo->actualFuelCells = simulation.fuelCells;
            failureInfo->runningFuelCells = simulation.runningCells;
        }
        return std::nullopt;
    }
    std::vector<AssemblyLayerBounds> layerBounds =
        buildAssemblyLayerBounds(layerGrid, origins, grid);
    if (std::any_of(layerBounds.begin(), layerBounds.end(), [](const AssemblyLayerBounds& bounds)
        {
            return !bounds.valid;
        }))
    {
        if (failureInfo != nullptr)
        {
            failureInfo->kind = AssemblyFailureKind::PlanMapping;
        }
        return std::nullopt;
    }
    return AssemblyState{
        std::move(grid),
        std::move(*plan),
        std::move(simulation),
        std::move(reports),
        std::move(layerBounds),
        horizontalAligned,
    };
}

std::optional<MassProductionActivationCandidate> fillMassProductionLayerCooling(
    MassProductionActivationCandidate candidate,
    const BuildRequest& request,
    const std::atomic_bool* cancelRequested)
{
    NCFR_PERF_SCOPE(massProductionLayerFillNs);
    NCFR_PERF_COUNT(massProductionLayerFillCalls);
    throwIfCancelled(cancelRequested);
    const SupportBlockOptions supportOptions{
        request.selectedModeratorTypeIndices,
        request.selectedReflectorTypeIndices,
    };
    fillSupportBlocks(candidate.grid, &supportOptions, &candidate.plan.protectedPositions);
    pruneInactiveSupport(candidate.grid, &candidate.plan.protectedPositions);
    const FuelSimulation simulation = simulateMixedFuel(candidate.grid);
    candidate.reports = validateMassProductionActivation(candidate.grid, request, candidate.plan, cancelRequested);
    for (const MassProductionLayerReport& report : candidate.reports)
    {
        if (report.failure != MassProductionLayerFailure::None)
        {
            return std::nullopt;
        }
    }
    if (hasInvalidSinks(candidate.grid, simulation) ||
        simulation.runningCells != simulation.fuelCells)
    {
        return std::nullopt;
    }
#ifndef NDEBUG
    {
        int validSinkCount = 0;
        for (const Pos& position : candidate.grid.interiorPositions())
        {
            const int index = candidate.grid.index(position.x, position.y, position.z);
            if (candidate.grid.atIndex(index).kind == BlockKind::Sink &&
                simulation.validSinks.at(static_cast<size_t>(index)))
            {
                ++validSinkCount;
            }
        }
        std::ostringstream detail;
        detail << "grid=" << candidate.grid.internalA() << "x" << candidate.grid.internalB() << "x"
               << candidate.grid.internalC()
               << " cooling=" << simulation.cooling
               << " rawHeating=" << simulation.rawHeating
               << " validSinks=" << validSinkCount;
        NCFR_PERF_CHECKPOINT("massProduction.layer.fill", detail.str().c_str());
    }
#endif
    return candidate;
}

const char* assemblyFailureName(AssemblyFailureKind kind)
{
    switch (kind)
    {
    case AssemblyFailureKind::None: return "none";
    case AssemblyFailureKind::GridBuild: return "gridBuild";
    case AssemblyFailureKind::PlanMapping: return "planMapping";
    case AssemblyFailureKind::SourcePlacement: return "sourcePlacement";
    case AssemblyFailureKind::ActivationValidation: return "activationValidation";
    case AssemblyFailureKind::InvalidSinks: return "invalidSinks";
    case AssemblyFailureKind::FuelCountMismatch: return "fuelCountMismatch";
    }
    return "unknown";
}

std::string assemblyFailureCountsLabel(const std::array<int, 7>& counts)
{
    std::ostringstream os;
    os << "gridBuild=" << counts.at(static_cast<size_t>(AssemblyFailureKind::GridBuild))
       << ",planMapping=" << counts.at(static_cast<size_t>(AssemblyFailureKind::PlanMapping))
       << ",sourcePlacement=" << counts.at(static_cast<size_t>(AssemblyFailureKind::SourcePlacement))
       << ",activationValidation=" << counts.at(static_cast<size_t>(AssemblyFailureKind::ActivationValidation))
       << ",invalidSinks=" << counts.at(static_cast<size_t>(AssemblyFailureKind::InvalidSinks))
       << ",fuelCountMismatch=" << counts.at(static_cast<size_t>(AssemblyFailureKind::FuelCountMismatch));
    return os.str();
}

void recordAssemblyFailureCounter(AssemblyFailureKind kind)
{
    switch (kind)
    {
    case AssemblyFailureKind::GridBuild:
        NCFR_PERF_COUNT(massProductionAssemblyGridRejects);
        break;
    case AssemblyFailureKind::PlanMapping:
        NCFR_PERF_COUNT(massProductionAssemblyPlanRejects);
        break;
    case AssemblyFailureKind::SourcePlacement:
        NCFR_PERF_COUNT(massProductionAssemblySourceRejects);
        break;
    case AssemblyFailureKind::ActivationValidation:
        NCFR_PERF_COUNT(massProductionAssemblyActivationRejects);
        break;
    case AssemblyFailureKind::InvalidSinks:
        NCFR_PERF_COUNT(massProductionAssemblyInvalidSinkRejects);
        break;
    case AssemblyFailureKind::FuelCountMismatch:
        NCFR_PERF_COUNT(massProductionAssemblyFuelCountRejects);
        break;
    case AssemblyFailureKind::None:
        break;
    }
}

std::optional<MassProductionActivationCandidate> assembleMassProductionLayers(
    const BuildRequest& request,
    const MassProductionActivationCandidate& layerCandidate,
    const std::atomic_bool* cancelRequested,
    MassProductionSearchFailure* failure)
{
    NCFR_PERF_SCOPE(massProductionLayerAssemblyNs);
    NCFR_PERF_COUNT(massProductionLayerAssemblyCalls);
    const MassProductionSpec& spec = *request.massProduction;
    const int layerCount = spec.heightCells;
    std::array<int, 7> candidateFailureCounts{};
    AssemblyFailureInfo firstCandidateFailure;
    const auto recordFailure = [&](const AssemblyFailureInfo& info)
    {
        if (info.kind == AssemblyFailureKind::None)
        {
            return;
        }
        ++candidateFailureCounts.at(static_cast<size_t>(info.kind));
        if (firstCandidateFailure.kind == AssemblyFailureKind::None)
        {
            firstCandidateFailure = info;
        }
        recordAssemblyFailureCounter(info.kind);
    };
    std::optional<AssemblyState> accepted;
    int acceptedPitch = 0;
    for (int layerPitch : kMassProductionLayerPitches)
    {
        throwIfCancelled(cancelRequested);
        AssemblyFailureInfo initialFailure;
        std::optional<AssemblyState> current = evaluateAssemblyGrid(
            layerCandidate.grid,
            request,
            layerCandidate.grid,
            layerCandidate.plan,
            {Pos{0, 0, 0}},
            true,
            cancelRequested,
            &initialFailure);
        if (!current.has_value())
        {
            recordFailure(initialFailure);
#ifndef NDEBUG
            {
                std::ostringstream detail;
                detail << "pitch=" << layerPitch
                       << " failure=" << assemblyFailureName(initialFailure.kind)
                       << " layerFailure=" << static_cast<int>(initialFailure.layerFailure)
                       << " sourceRoot=" << initialFailure.sourceRootIndex;
                NCFR_PERF_CHECKPOINT("massProduction.layerAssembly.initialRejected", detail.str().c_str());
            }
#endif
            recordActivationFailure(failure, MassProductionSearchStage::Geometry, MassProductionLayerFailure::None, -1, {}, "单层散热模板无法通过初始拼合校验。");
            continue;
        }

        bool pitchAccepted = true;
        for (int layerIndex = 1; layerIndex < layerCount; ++layerIndex)
        {
            throwIfCancelled(cancelRequested);
            std::array<int, 7> layerFailureCounts{};
            AssemblyFailureInfo firstLayerFailure;
            const auto recordLayerFailure = [&](const AssemblyFailureInfo& info)
            {
                if (info.kind == AssemblyFailureKind::None)
                {
                    return;
                }
                ++layerFailureCounts.at(static_cast<size_t>(info.kind));
                if (firstLayerFailure.kind == AssemblyFailureKind::None)
                {
                    firstLayerFailure = info;
                }
                recordFailure(info);
            };

            const Pos& previousOrigin = current->plan.layerOrigins.back();
            Pos translation = previousOrigin;
            translation.y += layerPitch;
#ifndef NDEBUG
            {
                std::ostringstream detail;
                detail << "pitch=" << layerPitch
                       << " layer=" << layerIndex
                       << " translation=" << translation.x << "," << translation.y << "," << translation.z;
                NCFR_PERF_CHECKPOINT("massProduction.layerAssembly.attempt", detail.str().c_str());
            }
#endif

            std::optional<AssemblyState> next;
            int attempts = 0;
            int trimmedFallbacks = 0;
            int trimmedSinks = 0;
            int lowerTrimFallbacks = 0;
            int lowerTrimmedSinks = 0;
            constexpr std::array<bool, 2> trimModes = {{false, true}};
            for (bool allowLowerLayerSinkTrim : trimModes)
            {
                ++attempts;
                std::optional<AssemblyGridBuild> build = appendAssemblyLayer(
                    current->grid,
                    current->plan.layerOrigins,
                    current->layerBounds,
                    layerCandidate.grid,
                    translation,
                    allowLowerLayerSinkTrim,
                    request.maximumSize);
                if (!build.has_value())
                {
                    AssemblyFailureInfo info;
                    info.kind = AssemblyFailureKind::GridBuild;
                    info.layerIndex = layerIndex;
                    info.translation = translation;
                    recordLayerFailure(info);
                    continue;
                }
                if (build->trimmedSinks > 0)
                {
                    ++trimmedFallbacks;
                    trimmedSinks += build->trimmedSinks;
                }
                if (build->trimmedLowerLayer)
                {
                    ++lowerTrimFallbacks;
                    lowerTrimmedSinks += build->lowerTrimmedSinks;
                }
                AssemblyFailureInfo candidateFailure;
                std::optional<AssemblyState> candidate = evaluateAssemblyGrid(
                    std::move(build->grid),
                    request,
                    layerCandidate.grid,
                    layerCandidate.plan,
                    build->layerOrigins,
                    build->horizontalAligned,
                    cancelRequested,
                    &candidateFailure);
                candidateFailure.translation = translation;
                if (candidateFailure.layerIndex < 0)
                {
                    candidateFailure.layerIndex = layerIndex;
                }
                if (candidate.has_value())
                {
                    next = std::move(candidate);
                    break;
                }
                recordLayerFailure(candidateFailure);
            }
            if (!next.has_value())
            {
#ifndef NDEBUG
                {
                    const std::array<int, 7> searchFailureCounts{
                        0,
                        static_cast<int>(perf::counters().massProductionAssemblyGridRejects),
                        static_cast<int>(perf::counters().massProductionAssemblyPlanRejects),
                        static_cast<int>(perf::counters().massProductionAssemblySourceRejects),
                        static_cast<int>(perf::counters().massProductionAssemblyActivationRejects),
                        static_cast<int>(perf::counters().massProductionAssemblyInvalidSinkRejects),
                        static_cast<int>(perf::counters().massProductionAssemblyFuelCountRejects),
                    };
                    std::ostringstream detail;
                    detail << "pitch=" << layerPitch
                           << " layer=" << layerIndex
                           << " attempts=" << attempts
                           << " grid=" << current->grid.internalA() << "x" << current->grid.internalB() << "x" << current->grid.internalC()
                           << " translation=" << translation.x << "," << translation.y << "," << translation.z
                           << " layerFailures={" << assemblyFailureCountsLabel(layerFailureCounts) << "}"
                           << " candidateFailures={" << assemblyFailureCountsLabel(candidateFailureCounts) << "}"
                           << " searchFailures={" << assemblyFailureCountsLabel(searchFailureCounts) << "}"
                           << " firstFailure=" << assemblyFailureName(firstLayerFailure.kind)
                           << " firstLayer=" << firstLayerFailure.layerIndex
                           << " firstLayerFailure=" << static_cast<int>(firstLayerFailure.layerFailure)
                           << " firstTranslation=" << firstLayerFailure.translation.x << "," << firstLayerFailure.translation.y << "," << firstLayerFailure.translation.z
                           << " trimFallbacks=" << trimmedFallbacks
                           << " trimmedSinks=" << trimmedSinks
                           << " lowerTrimFallbacks=" << lowerTrimFallbacks
                           << " lowerTrimmedSinks=" << lowerTrimmedSinks;
                    NCFR_PERF_CHECKPOINT("massProduction.layerAssembly.rejected", detail.str().c_str());
                }
#endif
                const MassProductionSearchStage stage =
                    firstLayerFailure.kind == AssemblyFailureKind::ActivationValidation
                        ? MassProductionSearchStage::ActivationValidation
                        : MassProductionSearchStage::Geometry;
                std::ostringstream reason;
                reason << "层距 " << layerPitch << " 无法加入第 " << layerIndex + 1 << " 层。";
                recordActivationFailure(failure, stage, firstLayerFailure.layerFailure, layerIndex, {}, reason.str());
                pitchAccepted = false;
                break;
            }
#ifndef NDEBUG
            {
                std::ostringstream detail;
                detail << "pitch=" << layerPitch
                       << " layer=" << layerIndex
                       << " grid=" << next->grid.internalA() << "x" << next->grid.internalB() << "x" << next->grid.internalC()
                       << " cooling=" << next->simulation.cooling
                       << " margin=" << overallCoolingMargin(next->simulation)
                       << " trimFallbacks=" << trimmedFallbacks
                       << " trimmedSinks=" << trimmedSinks
                       << " lowerTrimFallbacks=" << lowerTrimFallbacks
                       << " lowerTrimmedSinks=" << lowerTrimmedSinks;
                NCFR_PERF_CHECKPOINT("massProduction.layerAssembly.accepted", detail.str().c_str());
            }
#endif
            current = std::move(next);
        }
        if (pitchAccepted && current.has_value())
        {
            accepted = std::move(current);
            acceptedPitch = layerPitch;
            break;
        }
    }
    if (!accepted.has_value())
    {
        recordActivationFailure(failure, MassProductionSearchStage::Geometry, MassProductionLayerFailure::None, -1, {}, "量产层完整堆叠失败。");
        return std::nullopt;
    }
#ifndef NDEBUG
    {
        std::ostringstream detail;
        detail << "pitch=" << acceptedPitch
               << " layers=" << accepted->plan.layers.size()
               << " grid=" << accepted->grid.internalA() << "x" << accepted->grid.internalB() << "x" << accepted->grid.internalC()
               << " cooling=" << accepted->simulation.cooling
               << " rawHeating=" << accepted->simulation.rawHeating
               << " margin=" << overallCoolingMargin(accepted->simulation);
        NCFR_PERF_CHECKPOINT("massProduction.layerAssembly.final", detail.str().c_str());
    }
#endif
    return MassProductionActivationCandidate{
        std::move(accepted->grid),
        std::move(accepted->plan),
        std::move(accepted->reports),
    };
}

} // namespace

Grid placeMassProductionFuels(const BuildRequest& request,
                              const MassProductionGeometryPlan& geometry,
                              const std::atomic_bool* cancelRequested)
{
    if (!request.massProduction.has_value())
    {
        throw std::invalid_argument("量产燃料预放置需要量产规格。");
    }
    validateRequest(request);
    if (geometry.fuelNodes.size() != static_cast<size_t>(request.massProduction->cellCount()))
    {
        throw std::invalid_argument("量产几何与请求规格不一致。");
    }

    Grid grid = makeShell(geometry.internalA, geometry.internalB, geometry.internalC);
    for (const MassProductionFuelNode& node : geometry.fuelNodes)
    {
        throwIfCancelled(cancelRequested);
        if (!grid.isInterior(node.position.x, node.position.y, node.position.z) ||
            node.fuelIndex < 0 ||
            node.fuelIndex >= static_cast<int>(fuels().size()))
        {
            throw std::runtime_error("量产燃料预放置超出内部网格。");
        }
        grid.at(node.position.x, node.position.y, node.position.z) = {
            BlockKind::FuelCell,
            node.fuelIndex,
        };
    }
    return grid;
}

std::vector<MassProductionLayerReport> validateMassProductionActivation(
    const Grid& grid,
    const BuildRequest& request,
    const MassProductionActivationPlan& plan,
    const std::atomic_bool* cancelRequested)
{
    NCFR_PERF_SCOPE(massProductionValidationNs);
    if (!request.massProduction.has_value())
    {
        throw std::invalid_argument("量产激活校验需要量产规格。");
    }
    validateRequest(request);
    const MassProductionSpec& spec = *request.massProduction;
    const FuelSimulation simulation = simulateMixedFuel(grid);
    std::vector<MassProductionLayerReport> reports;
    reports.reserve(static_cast<size_t>(spec.heightCells));

    std::set<int> allExpectedFuels;
    std::map<int, int> expectedFuelTypes;
    std::set<int> allExpectedMaterials;
    std::set<int> allExpectedSources;
    std::set<std::pair<int, int>> allExpectedFuelEdges;
    for (const MassProductionLayerActivationPlan& layer : plan.layers)
    {
        allExpectedFuels.insert(layer.fuelIndices.begin(), layer.fuelIndices.end());
        for (const Pos& source : layer.sourcePositions)
        {
            allExpectedSources.insert(grid.index(source.x, source.y, source.z));
        }
        for (const MassProductionLinePlan& line : layer.fuelLines)
        {
            for (const Pos& position : line.moderatorPositions)
            {
                allExpectedMaterials.insert(grid.index(position.x, position.y, position.z));
            }
            allExpectedFuelEdges.insert({
                std::min(line.firstFuelIndex, line.secondFuelIndex),
                std::max(line.firstFuelIndex, line.secondFuelIndex),
            });
        }
        for (const MassProductionReflectorChannel& channel : layer.reflectorChannels)
        {
            for (const Pos& position : channel.moderatorPositions)
            {
                allExpectedMaterials.insert(grid.index(position.x, position.y, position.z));
            }
            allExpectedMaterials.insert(grid.index(channel.reflectorPosition.x, channel.reflectorPosition.y, channel.reflectorPosition.z));
        }
    }
    for (const MassProductionFuelNode& node : plan.geometry.fuelNodes)
    {
        expectedFuelTypes[node.gridIndex] = node.fuelIndex;
    }

    if (allExpectedFuels.size() != static_cast<size_t>(spec.cellCount()) ||
        simulation.fuelCells != spec.cellCount() ||
        simulation.runningCells != simulation.fuelCells ||
        !hasSafeFuelFlux(grid, simulation))
    {
        MassProductionLayerReport globalReport;
        globalReport.layerIndex = -1;
        globalReport.expectedFuelCells = spec.cellCount();
        globalReport.runningFuelCells = simulation.runningCells;
        globalReport.failure = simulation.runningCells != simulation.fuelCells ?
            MassProductionLayerFailure::NotRunning :
            MassProductionLayerFailure::UnsafeFlux;
        reports.push_back(globalReport);
        return reports;
    }

    for (const MassProductionLayerActivationPlan& layer : plan.layers)
    {
        throwIfCancelled(cancelRequested);
        MassProductionLayerReport report;
        report.layerIndex = layer.layerIndex;
        report.fuelY = layer.fuelY;
        report.expectedFuelCells = spec.lengthCells * spec.widthCells;
        report.ignitionComponents = static_cast<int>(layer.chainIndices.size());
        report.requiredSourceCount = 0;
        for (int chainIndex : layer.chainIndices)
        {
            const MassProductionChainPlan& chain =
                plan.geometry.chains.at(static_cast<size_t>(chainIndex));
            const MassProductionFuelNode& root =
                plan.geometry.fuelNodes.at(static_cast<size_t>(chain.rootFuelOrdinal));
            if (!fuels().at(static_cast<size_t>(root.fuelIndex)).selfPriming)
            {
                ++report.requiredSourceCount;
            }
        }
        report.effectiveSourceCount = static_cast<int>(layer.sourcePositions.size());

        const std::set<int> expectedFuels(layer.fuelIndices.begin(), layer.fuelIndices.end());
        std::set<int> expectedMaterials;
        std::vector<std::vector<int>> adjacency(static_cast<size_t>(grid.volume()));
        for (const MassProductionLinePlan& line : layer.fuelLines)
        {
            if (line.firstFuelIndex < 0 || line.firstFuelIndex >= grid.volume() ||
                line.secondFuelIndex < 0 || line.secondFuelIndex >= grid.volume() ||
                expectedFuels.find(line.firstFuelIndex) == expectedFuels.end() ||
                expectedFuels.find(line.secondFuelIndex) == expectedFuels.end() ||
                line.direction < 0 ||
                line.direction >= static_cast<int>(kNeutronDirections.size()) ||
                line.moderatorPositions.size() != line.moderatorTypes.size())
            {
                report.failure = MassProductionLayerFailure::InvalidActivationMaterial;
                continue;
            }
            const Pos first = positionForIndex(grid, line.firstFuelIndex);
            for (size_t index = 0; index < line.moderatorPositions.size(); ++index)
            {
                const Pos expectedPosition = offsetPosition(first, line.direction, static_cast<int>(index + 1U));
                const Pos& actual = line.moderatorPositions.at(index);
                if (!samePosition(expectedPosition, actual) ||
                    grid.at(actual.x, actual.y, actual.z).kind != BlockKind::Moderator ||
                    grid.at(actual.x, actual.y, actual.z).type != line.moderatorTypes.at(index))
                {
                    report.failure = MassProductionLayerFailure::InvalidActivationMaterial;
                }
                expectedMaterials.insert(grid.index(actual.x, actual.y, actual.z));
            }
            const Fuel& firstFuel = fuels().at(static_cast<size_t>(grid.atIndex(line.firstFuelIndex).type));
            const Fuel& secondFuel = fuels().at(static_cast<size_t>(grid.atIndex(line.secondFuelIndex).type));
            const NeutronLineResult result =
                traceNeutronLine(grid, firstFuel, first, kNeutronDirections.at(static_cast<size_t>(line.direction)));
            if (result.endpoint != NeutronLineEndpoint::FuelCell ||
                result.targetIndex != line.secondFuelIndex ||
                !nearlyEqual(result.flux, line.estimatedFlux) ||
                result.flux + kMassProductionFluxEpsilon < secondFuel.criticality ||
                result.flux > 2.0 * secondFuel.criticality + kMassProductionFluxEpsilon)
            {
                report.failure = MassProductionLayerFailure::IgnitionNotPropagated;
            }
            adjacency.at(static_cast<size_t>(line.firstFuelIndex)).push_back(line.secondFuelIndex);
            adjacency.at(static_cast<size_t>(line.secondFuelIndex)).push_back(line.firstFuelIndex);
        }

        for (const MassProductionReflectorChannel& channel : layer.reflectorChannels)
        {
            if (channel.fuelIndex < 0 || channel.fuelIndex >= grid.volume() ||
                expectedFuels.find(channel.fuelIndex) == expectedFuels.end() ||
                channel.direction < 0 ||
                channel.direction >= static_cast<int>(kNeutronDirections.size()))
            {
                report.failure = MassProductionLayerFailure::InvalidActivationMaterial;
                continue;
            }
            const Pos root = positionForIndex(grid, channel.fuelIndex);
            for (size_t index = 0; index < channel.moderatorPositions.size(); ++index)
            {
                const Pos expectedPosition = offsetPosition(root, channel.direction, static_cast<int>(index + 1U));
                const Pos& actual = channel.moderatorPositions.at(index);
                if (!samePosition(expectedPosition, actual) ||
                    grid.at(actual.x, actual.y, actual.z).kind != BlockKind::Moderator ||
                    grid.at(actual.x, actual.y, actual.z).type != channel.moderatorTypes.at(index))
                {
                    report.failure = MassProductionLayerFailure::InvalidActivationMaterial;
                }
                expectedMaterials.insert(grid.index(actual.x, actual.y, actual.z));
            }
            expectedMaterials.insert(grid.index(channel.reflectorPosition.x, channel.reflectorPosition.y, channel.reflectorPosition.z));
        }

        for (size_t index = 0; index < layer.sourcePositions.size(); ++index)
        {
            const Pos& source = layer.sourcePositions.at(index);
            if (!grid.isBoundary(source.x, source.y, source.z) ||
                grid.at(source.x, source.y, source.z).kind != BlockKind::Source)
            {
                report.failure = MassProductionLayerFailure::MissingIgnitionSource;
                continue;
            }
            const int target = sourcePrimingTargetIndex(grid, source);
            if (target < 0 ||
                target != layer.sourceTargetIndices.at(index) ||
                expectedFuels.find(target) == expectedFuels.end())
            {
                report.failure = MassProductionLayerFailure::InvalidSourceTarget;
            }
        }

        const std::set<int> seeded(layer.seededFuelIndices.begin(), layer.seededFuelIndices.end());
        std::vector<unsigned char> reached(static_cast<size_t>(grid.volume()), 0U);
        std::deque<int> queue;
        for (int index : seeded)
        {
            if (expectedFuels.find(index) != expectedFuels.end())
            {
                reached.at(static_cast<size_t>(index)) = 1U;
                queue.push_back(index);
            }
        }
        while (!queue.empty())
        {
            const int current = queue.front();
            queue.pop_front();
            for (int next : adjacency.at(static_cast<size_t>(current)))
            {
                if (!reached.at(static_cast<size_t>(next)))
                {
                    reached.at(static_cast<size_t>(next)) = 1U;
                    queue.push_back(next);
                }
            }
        }

        int actualFuelCells = 0;
        double minimumFlux = std::numeric_limits<double>::max();
        double maximumFlux = std::numeric_limits<double>::lowest();
        for (int index : expectedFuels)
        {
            const Pos position = positionForIndex(grid, index);
            const Block& block = grid.atIndex(index);
            const auto expectedFuel = expectedFuelTypes.find(index);
            if (block.kind != BlockKind::FuelCell ||
                expectedFuel == expectedFuelTypes.end() ||
                block.type != expectedFuel->second)
            {
                report.failure = MassProductionLayerFailure::MissingFuel;
                continue;
            }
            const Fuel& fuel = fuels().at(static_cast<size_t>(block.type));
            ++actualFuelCells;
            if (reached.at(static_cast<size_t>(index)))
            {
                ++report.propagatedFuelCells;
            }
            if (!simulation.functionalCells.at(static_cast<size_t>(index)))
            {
                report.failure = MassProductionLayerFailure::NotRunning;
            }
            const double flux = simulation.fluxByIndex.at(static_cast<size_t>(index));
            minimumFlux = std::min(minimumFlux, flux);
            maximumFlux = std::max(maximumFlux, flux);
            if (!hasSafeFlux(flux, fuel))
            {
                report.failure = MassProductionLayerFailure::UnsafeFlux;
            }
            if (!verticalPathIsIsolated(grid, position))
            {
                report.failure = MassProductionLayerFailure::CrossLayerLink;
            }

            for (int directionIndex = 0; directionIndex < static_cast<int>(kNeutronDirections.size()); ++directionIndex)
            {
                const NeutronLineResult result =
                    traceNeutronLine(grid, fuel, position, kNeutronDirections.at(static_cast<size_t>(directionIndex)));
                if (result.endpoint == NeutronLineEndpoint::FuelCell)
                {
                    const Pos target = positionForIndex(grid, result.targetIndex);
                    const std::pair<int, int> edge{
                        std::min(index, result.targetIndex),
                        std::max(index, result.targetIndex),
                    };
                    if (target.y != layer.fuelY ||
                        allExpectedFuelEdges.find(edge) == allExpectedFuelEdges.end())
                    {
                        report.failure = MassProductionLayerFailure::CrossLayerLink;
                    }
                }
            }
        }
        if (actualFuelCells != report.expectedFuelCells)
        {
            report.failure = MassProductionLayerFailure::MissingFuel;
        }
        if (report.propagatedFuelCells != report.expectedFuelCells)
        {
            report.failure = MassProductionLayerFailure::IgnitionNotPropagated;
        }
        if (static_cast<int>(layer.sourcePositions.size()) < report.requiredSourceCount)
        {
            report.failure = MassProductionLayerFailure::MissingIgnitionSource;
        }
        if (minimumFlux != std::numeric_limits<double>::max())
        {
            report.minimumFlux = minimumFlux;
            report.maximumFlux = maximumFlux;
        }
        reports.push_back(std::move(report));
    }

    for (const Pos& position : grid.interiorPositions())
    {
        const int index = grid.index(position.x, position.y, position.z);
        const Block& block = grid.atIndex(index);
        if (block.kind == BlockKind::Shield)
        {
            reports.front().failure = MassProductionLayerFailure::InvalidActivationMaterial;
            break;
        }
        if ((block.kind == BlockKind::Moderator || block.kind == BlockKind::Reflector) &&
            allExpectedMaterials.find(index) == allExpectedMaterials.end())
        {
            reports.front().failure = MassProductionLayerFailure::InvalidActivationMaterial;
            break;
        }
        if (block.kind == BlockKind::Source && allExpectedSources.find(index) == allExpectedSources.end())
        {
            reports.front().failure = MassProductionLayerFailure::InvalidSourceTarget;
            break;
        }
    }
    return reports;
}

namespace {

bool visitMassProductionGeometryCandidates(
    const BuildRequest& request,
    const MassProductionActivationCandidateVisitor& visitor,
    const std::atomic_bool* cancelRequested,
    MassProductionSearchFailure* lastFailure)
{
    const MassProductionSpec& spec = *request.massProduction;
    MassProductionSearchFailure searchFailure;
    bool foundCandidate = false;
    bool visitedAnyGeometry = false;
    const auto tryGeometry = [&](MassProductionGeometryPlan&& geometry)
    {
        visitedAnyGeometry = true;
        assignMassProductionFuelIndices(request, geometry);
        if (searchGeometryCandidate(request, geometry, cancelRequested, visitor, &searchFailure))
        {
            foundCandidate = true;
            return true;
        }
        return false;
    };
    visitMassProductionGeometries(spec, request.maximumSize, cancelRequested, tryGeometry);
    if (foundCandidate)
    {
        return true;
    }
    if (!visitedAnyGeometry)
    {
        if (lastFailure != nullptr)
        {
            recordActivationFailure(lastFailure, MassProductionSearchStage::Geometry, MassProductionLayerFailure::None, -1, {}, "所有链节距候选均超过内部网格上限。");
        }
        return false;
    }

    if (lastFailure != nullptr)
    {
        if (searchFailure.stage == MassProductionSearchStage::None)
        {
            searchFailure = {MassProductionSearchStage::ActivationValidation, MassProductionLayerFailure::IgnitionNotPropagated, -1, {}, "当前链节距未找到通过全部激活校验的方案。"};
        }
        recordActivationFailure(lastFailure, searchFailure.stage, searchFailure.layerFailure, searchFailure.layerIndex, searchFailure.position, searchFailure.reason);
    }
#ifndef NDEBUG
    {
        std::ostringstream detail;
        detail << "stage=" << static_cast<int>(searchFailure.stage)
               << " layerFailure=" << static_cast<int>(searchFailure.layerFailure)
               << " layer=" << searchFailure.layerIndex
               << " position=" << searchFailure.position.x << "," << searchFailure.position.y << "," << searchFailure.position.z
               << " reason=" << searchFailure.reason;
        NCFR_PERF_CHECKPOINT("massProduction.activation.exhausted", detail.str().c_str());
    }
#endif
    return false;
}

} // namespace

bool visitMassProductionActivationCandidates(
    const BuildRequest& request,
    const MassProductionActivationCandidateVisitor& visitor,
    const std::atomic_bool* cancelRequested,
    MassProductionSearchFailure* lastFailure)
{
    if (!request.massProduction.has_value())
    {
        throw std::invalid_argument("量产激活搜索需要量产规格。");
    }
    validateRequest(request);
    if (!visitor)
    {
        throw std::invalid_argument("量产激活候选访问回调不能为空。");
    }

    BuildRequest normalizedRequest = request;
    std::sort(normalizedRequest.selectedModeratorTypeIndices.begin(), normalizedRequest.selectedModeratorTypeIndices.end());
    normalizedRequest.selectedModeratorTypeIndices.erase(
        std::unique(normalizedRequest.selectedModeratorTypeIndices.begin(), normalizedRequest.selectedModeratorTypeIndices.end()),
        normalizedRequest.selectedModeratorTypeIndices.end());

    const MassProductionSpec& spec = *request.massProduction;
    BuildRequest layerRequest = normalizedRequest;
    layerRequest.massProduction = MassProductionSpec{spec.lengthCells, spec.widthCells, 1};

    MassProductionSearchFailure layerFailure;
    const auto layerVisitor = [&](MassProductionActivationCandidate&& layerCandidate)
    {
        std::optional<MassProductionActivationCandidate> filled =
            fillMassProductionLayerCooling(std::move(layerCandidate), layerRequest, cancelRequested);
        if (!filled.has_value())
        {
            return false;
        }
        std::optional<MassProductionActivationCandidate> assembled =
            assembleMassProductionLayers(normalizedRequest, *filled, cancelRequested, &layerFailure);
        if (!assembled.has_value())
        {
            return false;
        }
        return visitor(std::move(*assembled));
    };
    if (visitMassProductionGeometryCandidates(layerRequest, layerVisitor, cancelRequested, &layerFailure))
    {
        return true;
    }
    if (lastFailure != nullptr)
    {
        recordActivationFailure(lastFailure, layerFailure.stage, layerFailure.layerFailure, layerFailure.layerIndex, layerFailure.position, layerFailure.reason);
    }
    return false;
}

std::optional<MassProductionActivationCandidate> findMassProductionActivation(
    const BuildRequest& request,
    const std::atomic_bool* cancelRequested,
    MassProductionSearchFailure* lastFailure)
{
    std::optional<MassProductionActivationCandidate> candidate;
    const auto visitor = [&candidate](MassProductionActivationCandidate&& value)
    {
        candidate = std::move(value);
        return true;
    };
    if (!visitMassProductionActivationCandidates(request, visitor, cancelRequested, lastFailure))
    {
        return std::nullopt;
    }
    return candidate;
}

} // namespace ncfr::optimizer_detail
