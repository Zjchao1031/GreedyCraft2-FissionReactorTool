#include "ReactorValidation.h"

#include "Data.h"
#include "Simulator.h"

#include <exception>
#include <string>
#include <utility>
#include <vector>

namespace ncfr {
namespace {

int boundaryExtremeCount(const Grid& grid, int x, int y, int z)
{
    int count = 0;
    if (x == 0 || x == grid.width() - 1)
    {
        ++count;
    }
    if (y == 0 || y == grid.height() - 1)
    {
        ++count;
    }
    if (z == 0 || z == grid.depth() - 1)
    {
        ++count;
    }
    return count;
}

void addIssue(ReactorValidationReport& report, ReactorValidationSeverity severity, std::string message, const std::vector<Pos>& positions = {})
{
    report.issues.push_back({
        severity,
        std::move(message),
        positions,
    });
}

bool hasValidBlockData(const Block& block)
{
    switch (block.kind)
    {
    case BlockKind::CellPort:
        return isGenericFuelCellPortType(block.type) ||
               (block.type >= 0 &&
                fuelCellPortFuelIndex(block.type) >= 0 &&
                fuelCellPortFuelIndex(block.type) < static_cast<int>(fuels().size()));
    case BlockKind::IrradiatorPort:
        return block.type == irradiatorPortType(FuelCellPortRole::Input) ||
               block.type == irradiatorPortType(FuelCellPortRole::Output);
    case BlockKind::FuelCell:
        return block.type >= 0 && block.type < static_cast<int>(fuels().size());
    case BlockKind::Moderator:
        return block.type >= 0 && block.type < static_cast<int>(moderatorTypes().size());
    case BlockKind::Reflector:
        return block.type >= 0 && block.type < static_cast<int>(reflectorTypes().size());
    case BlockKind::Shield:
        return block.type >= 0 && block.type < static_cast<int>(shieldTypes().size());
    case BlockKind::Irradiator:
        return block.type >= 0 && block.type < static_cast<int>(irradiatorRecipeTypes().size());
    case BlockKind::Sink:
        return block.type >= 0 && block.type < static_cast<int>(sinkTypes().size());
    default:
        return true;
    }
}

void addSorptionPairIssues(
    ReactorValidationReport& report,
    const char* partName,
    const std::vector<Pos>& inputs,
    const std::vector<Pos>& outputs)
{
    if (inputs.empty() && outputs.empty())
    {
        return;
    }
    if (inputs.empty())
    {
        addIssue(report, ReactorValidationSeverity::Error, std::string(partName) + "只有输出模式，缺少输入模式。", outputs);
    }
    if (outputs.empty())
    {
        addIssue(report, ReactorValidationSeverity::Error, std::string(partName) + "只有输入模式，缺少输出模式。", inputs);
    }
}

bool isTrackedFunctionalBlock(const Grid& grid, const FuelSimulation& simulation, int index)
{
    const Block& block = grid.atIndex(index);
    if (block.kind == BlockKind::Sink)
    {
        return simulation.validSinks.at(static_cast<size_t>(index));
    }
    if (block.kind == BlockKind::Shield)
    {
        return simulation.functionalShields.at(static_cast<size_t>(index));
    }
    if (block.kind == BlockKind::Irradiator &&
        block.type >= 0 &&
        block.type < static_cast<int>(irradiatorRecipeTypes().size()))
    {
        return irradiatorRecipeTypes().at(static_cast<size_t>(block.type)).heatPerFlux > 0.0 &&
               simulation.functionalIrradiators.at(static_cast<size_t>(index));
    }
    return false;
}

void validateStructure(const Grid& grid, ReactorValidationReport& report)
{
    std::vector<Pos> framePositions;
    std::vector<Pos> wallPositions;
    std::vector<Pos> interiorPositions;
    std::vector<Pos> controllerPositions;
    std::vector<Pos> invalidDataPositions;
    std::vector<Pos> cellPortInputs;
    std::vector<Pos> cellPortOutputs;
    std::vector<Pos> irradiatorPortInputs;
    std::vector<Pos> irradiatorPortOutputs;
    std::vector<Pos> ventInputs;
    std::vector<Pos> ventOutputs;

    for (int z = 0; z < grid.depth(); ++z)
    {
        for (int y = 0; y < grid.height(); ++y)
        {
            for (int x = 0; x < grid.width(); ++x)
            {
                const Pos position{x, y, z};
                const Block& block = grid.at(x, y, z);
                if (!hasValidBlockData(block))
                {
                    invalidDataPositions.push_back(position);
                }

                if (grid.isInterior(x, y, z))
                {
                    if (block.kind != BlockKind::Empty && !isFunctionalInterior(block.kind))
                    {
                        interiorPositions.push_back(position);
                    }
                    continue;
                }

                if (boundaryExtremeCount(grid, x, y, z) >= 2)
                {
                    if (block.kind != BlockKind::Casing)
                    {
                        framePositions.push_back(position);
                    }
                }
                else if (!isCasingLike(block.kind))
                {
                    wallPositions.push_back(position);
                }

                switch (block.kind)
                {
                case BlockKind::Controller:
                    controllerPositions.push_back(position);
                    break;
                case BlockKind::CellPort:
                    if (fuelCellPortRole(block.type) == FuelCellPortRole::Input)
                    {
                        cellPortInputs.push_back(position);
                    }
                    else
                    {
                        cellPortOutputs.push_back(position);
                    }
                    break;
                case BlockKind::IrradiatorPort:
                    if (irradiatorPortRole(block.type) == FuelCellPortRole::Input)
                    {
                        irradiatorPortInputs.push_back(position);
                    }
                    else
                    {
                        irradiatorPortOutputs.push_back(position);
                    }
                    break;
                case BlockKind::VentIn:
                    ventInputs.push_back(position);
                    break;
                case BlockKind::VentOut:
                    ventOutputs.push_back(position);
                    break;
                default:
                    break;
                }
            }
        }
    }

    if (!framePositions.empty())
    {
        addIssue(report, ReactorValidationSeverity::Error, "反应堆外壳边或角存在 " + std::to_string(framePositions.size()) + " 个非外壳方块。", framePositions);
    }
    if (!wallPositions.empty())
    {
        addIssue(report, ReactorValidationSeverity::Error, "反应堆外壳面存在 " + std::to_string(wallPositions.size()) + " 个非墙面方块。", wallPositions);
    }
    if (!interiorPositions.empty())
    {
        addIssue(report, ReactorValidationSeverity::Error, "反应堆内部存在 " + std::to_string(interiorPositions.size()) + " 个非反应堆功能方块。", interiorPositions);
    }
    if (controllerPositions.empty())
    {
        addIssue(report, ReactorValidationSeverity::Error, "未放置固态燃料裂变控制器。");
    }
    else if (controllerPositions.size() > 1U)
    {
        addIssue(report, ReactorValidationSeverity::Error, "放置了 " + std::to_string(controllerPositions.size()) + " 个固态燃料裂变控制器，必须恰好一个。", controllerPositions);
    }
    if (!invalidDataPositions.empty())
    {
        addIssue(report, ReactorValidationSeverity::Error, "存在 " + std::to_string(invalidDataPositions.size()) + " 个类型或配方索引无效的反应堆方块。", invalidDataPositions);
    }

    addSorptionPairIssues(report, "燃料单元端口", cellPortInputs, cellPortOutputs);
    addSorptionPairIssues(report, "辐照器端口", irradiatorPortInputs, irradiatorPortOutputs);
    addSorptionPairIssues(report, "通风口", ventInputs, ventOutputs);
}

void validateSimulation(const Grid& grid, FuelSimulation simulation, ReactorValidationReport& report)
{
    const size_t volume = static_cast<size_t>(grid.volume());
    if (simulation.fuelCells <= 0)
    {
        addIssue(report, ReactorValidationSeverity::Error, "未放置燃料单元，反应堆无法点火。");
    }
    else if (simulation.runningCells < simulation.fuelCells)
    {
        std::vector<Pos> inactivePositions;
        if (simulation.functionalCells.size() == volume)
        {
            for (const Pos& position : grid.interiorPositions())
            {
                const int index = grid.index(position.x, position.y, position.z);
                if (grid.atIndex(index).kind == BlockKind::FuelCell &&
                    !simulation.functionalCells.at(static_cast<size_t>(index)))
                {
                    inactivePositions.push_back(position);
                }
            }
        }
        addIssue(report, ReactorValidationSeverity::Error, "有 " + std::to_string(simulation.fuelCells - simulation.runningCells) + " 个燃料单元未达到临界或未能运行（运行 " + std::to_string(simulation.runningCells) + "/" + std::to_string(simulation.fuelCells) + "）。", inactivePositions);
    }

    std::vector<Pos> invalidSinkPositions;
    if (simulation.validSinks.size() == volume)
    {
        for (const Pos& position : grid.interiorPositions())
        {
            const int index = grid.index(position.x, position.y, position.z);
            if (grid.atIndex(index).kind == BlockKind::Sink &&
                !simulation.validSinks.at(static_cast<size_t>(index)))
            {
                invalidSinkPositions.push_back(position);
            }
        }
    }
    if (!invalidSinkPositions.empty())
    {
        addIssue(report, ReactorValidationSeverity::Warning, "有 " + std::to_string(invalidSinkPositions.size()) + " 个散热器不满足摆放规则。", invalidSinkPositions);
    }

    if (simulation.minClusterMargin < 0)
    {
        addIssue(report, ReactorValidationSeverity::Error, "至少一个发热集群的散热余量不足（最小散热余量 " + std::to_string(simulation.minClusterMargin) + " H/t）。");
    }

    const WallConnectionResult wallConnections =
        evaluateHeatingClusterWallConnections(grid, simulation);
    if (wallConnections.heatingClusters <= 0)
    {
        addIssue(report, ReactorValidationSeverity::Error, "未检测到接入外壳的有效发热集群。");
    }
    else if (wallConnections.disconnectedHeatingClusters > 0)
    {
        addIssue(report, ReactorValidationSeverity::Error, "存在 " + std::to_string(wallConnections.disconnectedHeatingClusters) + " 个未连接到外壳的发热集群。", wallConnections.disconnectedHeatingClusterPositions);
    }

    if (simulation.disconnectedFunctionalBlocks > 0)
    {
        std::vector<Pos> disconnectedPositions;
        if (simulation.validSinks.size() == volume &&
            simulation.functionalShields.size() == volume &&
            simulation.functionalIrradiators.size() == volume &&
            simulation.heatingClusterBlocks.size() == volume)
        {
            for (int index = 0; index < grid.volume(); ++index)
            {
                if (isTrackedFunctionalBlock(grid, simulation, index) &&
                    !simulation.heatingClusterBlocks.at(static_cast<size_t>(index)))
                {
                    disconnectedPositions.push_back({
                        index % grid.width(),
                        (index / grid.width()) % grid.height(),
                        index / (grid.width() * grid.height()),
                    });
                }
            }
        }
        addIssue(report, ReactorValidationSeverity::Error, "有 " + std::to_string(simulation.disconnectedFunctionalBlocks) + " 个有效功能方块未接入发热集群。", disconnectedPositions);
    }

    if (simulation.fluxByIndex.size() != volume || simulation.functionalCells.size() != volume)
    {
        addIssue(report, ReactorValidationSeverity::Error, "模拟结果不完整，无法确认燃料单元的中子通量状态。");
    }
    else
    {
        std::vector<Pos> unsafeFluxPositions;
        for (const Pos& position : grid.interiorPositions())
        {
            const int index = grid.index(position.x, position.y, position.z);
            const Block& block = grid.atIndex(index);
            if (block.kind != BlockKind::FuelCell ||
                block.type < 0 ||
                block.type >= static_cast<int>(fuels().size()))
            {
                continue;
            }
            const Fuel& fuel = fuels().at(static_cast<size_t>(block.type));
            const double flux = simulation.fluxByIndex.at(static_cast<size_t>(index));
            if (flux > 2.0 * fuel.criticality + 1e-9)
            {
                unsafeFluxPositions.push_back(position);
            }
        }
        if (!unsafeFluxPositions.empty())
        {
            addIssue(report, ReactorValidationSeverity::Error, "有 " + std::to_string(unsafeFluxPositions.size()) + " 个燃料单元的中子通量超过两倍临界因子安全上限。", unsafeFluxPositions);
        }
    }
}

} // namespace

ReactorValidationReport validateReactorForOperation(const Grid& grid)
{
    ReactorValidationReport report;
    validateStructure(grid, report);

    bool hasInvalidBlockData = false;
    for (int index = 0; index < grid.volume(); ++index)
    {
        if (!hasValidBlockData(grid.atIndex(index)))
        {
            hasInvalidBlockData = true;
            break;
        }
    }

    if (!hasInvalidBlockData)
    {
        try
        {
            validateSimulation(grid, simulateMixedFuel(grid), report);
        }
        catch (const std::exception& exception)
        {
            addIssue(report, ReactorValidationSeverity::Error, std::string("反应堆模拟执行失败：") + exception.what());
        }
    }

    report.operable = report.errorCount() == 0;
    return report;
}

int ReactorValidationReport::errorCount() const noexcept
{
    int count = 0;
    for (const ReactorValidationIssue& issue : issues)
    {
        if (issue.severity == ReactorValidationSeverity::Error)
        {
            ++count;
        }
    }
    return count;
}

int ReactorValidationReport::warningCount() const noexcept
{
    int count = 0;
    for (const ReactorValidationIssue& issue : issues)
    {
        if (issue.severity == ReactorValidationSeverity::Warning)
        {
            ++count;
        }
    }
    return count;
}

} // namespace ncfr
