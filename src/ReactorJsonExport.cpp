#include "ReactorJsonExport.h"

#include "Data.h"

#include <QJsonArray>

#include <string>

namespace ncfr {
namespace {

QString fromUtf8String(const std::string& text)
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

QJsonObject sizeToJson(const Grid& grid)
{
    return {
        {QStringLiteral("x"), grid.internalA()},
        {QStringLiteral("y"), grid.internalB()},
        {QStringLiteral("z"), grid.internalC()},
    };
}

QJsonObject fullSizeToJson(const Grid& grid)
{
    return {
        {QStringLiteral("x"), grid.width()},
        {QStringLiteral("y"), grid.height()},
        {QStringLiteral("z"), grid.depth()},
    };
}

QJsonObject typedBlockDataToJson(const Block& block)
{
    QJsonObject typedData;
    const bool genericCellPort = block.kind == BlockKind::CellPort && isGenericFuelCellPortType(block.type);
    if (block.type < 0 && block.kind != BlockKind::Conductor && !genericCellPort)
    {
        return typedData;
    }

    switch (block.kind)
    {
    case BlockKind::Source:
        break;
    case BlockKind::CellPort:
    {
        const FuelCellPortRole role = fuelCellPortRole(block.type);
        typedData.insert(QStringLiteral("role"), role == FuelCellPortRole::Output ? QStringLiteral("output") : QStringLiteral("input"));
        typedData.insert(QStringLiteral("roleZh"), QString::fromUtf8(fuelCellPortRoleNameZh(role)));
        if (!genericCellPort)
        {
            const int fuelIndex = fuelCellPortFuelIndex(block.type);
            if (fuelIndex < 0 || fuelIndex >= static_cast<int>(fuels().size()))
            {
                break;
            }
            const Fuel& fuel = fuels().at(static_cast<size_t>(fuelIndex));
            typedData.insert(QStringLiteral("fuelIndex"), fuelIndex);
            typedData.insert(QStringLiteral("familyZh"), fromUtf8String(fuel.familyZh));
            typedData.insert(QStringLiteral("fuelNameZh"), fromUtf8String(fuel.nameZh));
        }
        break;
    }
    case BlockKind::IrradiatorPort:
    {
        const FuelCellPortRole role = irradiatorPortRole(block.type);
        typedData.insert(QStringLiteral("role"), role == FuelCellPortRole::Output ? QStringLiteral("output") : QStringLiteral("input"));
        typedData.insert(QStringLiteral("roleZh"), QString::fromUtf8(fuelCellPortRoleNameZh(role)));
        break;
    }
    case BlockKind::FuelCell:
    {
        const Fuel& fuel = fuels().at(static_cast<size_t>(block.type));
        typedData.insert(QStringLiteral("index"), block.type);
        typedData.insert(QStringLiteral("familyZh"), fromUtf8String(fuel.familyZh));
        typedData.insert(QStringLiteral("formZh"), fromUtf8String(fuel.formZh));
        typedData.insert(QStringLiteral("nameZh"), fromUtf8String(fuel.nameZh));
        typedData.insert(QStringLiteral("heat"), fuel.heat);
        typedData.insert(QStringLiteral("criticality"), fuel.criticality);
        typedData.insert(QStringLiteral("selfPriming"), fuel.selfPriming);
        break;
    }
    case BlockKind::Moderator:
    {
        const ModeratorType& moderator = moderatorTypes().at(static_cast<size_t>(block.type));
        typedData.insert(QStringLiteral("nameZh"), fromUtf8String(moderator.nameZh));
        typedData.insert(QStringLiteral("nameEn"), fromUtf8String(moderator.nameEn));
        typedData.insert(QStringLiteral("fluxFactor"), moderator.fluxFactor);
        break;
    }
    case BlockKind::Reflector:
    {
        const ReflectorType& reflector = reflectorTypes().at(static_cast<size_t>(block.type));
        typedData.insert(QStringLiteral("registryName"), fromUtf8String(reflector.registryName));
        typedData.insert(QStringLiteral("nameZh"), fromUtf8String(reflector.nameZh));
        typedData.insert(QStringLiteral("nameEn"), fromUtf8String(reflector.nameEn));
        typedData.insert(QStringLiteral("reflectivity"), reflector.reflectivity);
        break;
    }
    case BlockKind::Shield:
    {
        const ShieldType& shield = shieldTypes().at(static_cast<size_t>(block.type));
        typedData.insert(QStringLiteral("registryName"), fromUtf8String(shield.registryName));
        typedData.insert(QStringLiteral("nameZh"), fromUtf8String(shield.nameZh));
        typedData.insert(QStringLiteral("nameEn"), fromUtf8String(shield.nameEn));
        typedData.insert(QStringLiteral("heatPerFlux"), shield.heatPerFlux);
        break;
    }
    case BlockKind::Irradiator:
    {
        const IrradiatorRecipeType& recipe = irradiatorRecipeTypes().at(static_cast<size_t>(block.type));
        typedData.insert(QStringLiteral("registryName"), QStringLiteral("nuclearcraft:fission_irradiator"));
        typedData.insert(QStringLiteral("inputName"), fromUtf8String(recipe.inputName));
        typedData.insert(QStringLiteral("outputName"), fromUtf8String(recipe.outputName));
        typedData.insert(QStringLiteral("nameZh"), fromUtf8String(recipe.nameZh));
        typedData.insert(QStringLiteral("nameEn"), fromUtf8String(recipe.nameEn));
        typedData.insert(QStringLiteral("heatPerFlux"), recipe.heatPerFlux);
        break;
    }
    case BlockKind::Conductor:
        typedData.insert(QStringLiteral("registryName"), QStringLiteral("nuclearcraft:fission_conductor"));
        typedData.insert(QStringLiteral("nameZh"), QString::fromUtf8("裂变反应堆导体"));
        typedData.insert(QStringLiteral("nameEn"), QStringLiteral("Fission Reactor Conductor"));
        break;
    case BlockKind::Sink:
    {
        const SinkType& sink = sinkTypes().at(static_cast<size_t>(block.type));
        typedData.insert(QStringLiteral("index"), sink.index);
        typedData.insert(QStringLiteral("ruleId"), fromUtf8String(sink.ruleId));
        typedData.insert(QStringLiteral("sourceName"), fromUtf8String(sink.sourceName));
        typedData.insert(QStringLiteral("nameZh"), fromUtf8String(sink.nameZh));
        typedData.insert(QStringLiteral("cooling"), sink.cooling);
        typedData.insert(QStringLiteral("rule"), fromUtf8String(sink.rule));
        break;
    }
    default:
        break;
    }
    return typedData;
}

QJsonObject blockToJson(const Grid& grid, int x, int y, int z)
{
    const Block& block = grid.at(x, y, z);
    QJsonObject object{
        {QStringLiteral("x"), x},
        {QStringLiteral("y"), y},
        {QStringLiteral("z"), z},
        {QStringLiteral("kind"), blockKindKey(block.kind)},
        {QStringLiteral("type"), block.type},
        {QStringLiteral("displayName"), fromUtf8String(blockDisplayName(block))},
    };

    const QJsonObject typedData = typedBlockDataToJson(block);
    if (!typedData.isEmpty())
    {
        object.insert(QStringLiteral("data"), typedData);
    }
    return object;
}

QJsonArray positionsToJson(const std::vector<Pos>& positions)
{
    QJsonArray array;
    for (const Pos& position : positions)
    {
        array.append(QJsonObject{
            {QStringLiteral("x"), position.x},
            {QStringLiteral("y"), position.y},
            {QStringLiteral("z"), position.z},
        });
    }
    return array;
}

} // namespace

QString blockKindKey(BlockKind kind)
{
    switch (kind)
    {
    case BlockKind::Empty:
        return QStringLiteral("empty");
    case BlockKind::Casing:
        return QStringLiteral("casing");
    case BlockKind::Controller:
        return QStringLiteral("controller");
    case BlockKind::CellPort:
        return QStringLiteral("cell_port");
    case BlockKind::IrradiatorPort:
        return QStringLiteral("irradiator_port");
    case BlockKind::VentIn:
        return QStringLiteral("vent_in");
    case BlockKind::VentOut:
        return QStringLiteral("vent_out");
    case BlockKind::Source:
        return QStringLiteral("source");
    case BlockKind::FuelCell:
        return QStringLiteral("fuel_cell");
    case BlockKind::Moderator:
        return QStringLiteral("moderator");
    case BlockKind::Reflector:
        return QStringLiteral("reflector");
    case BlockKind::Shield:
        return QStringLiteral("shield");
    case BlockKind::Irradiator:
        return QStringLiteral("irradiator");
    case BlockKind::Conductor:
        return QStringLiteral("conductor");
    case BlockKind::Sink:
        return QStringLiteral("sink");
    }
    return QStringLiteral("unknown");
}

QJsonObject fuelToJson(int fuelIndex)
{
    const Fuel& fuel = fuels().at(static_cast<size_t>(fuelIndex));
    return {
        {QStringLiteral("index"), fuelIndex},
        {QStringLiteral("familyZh"), fromUtf8String(fuel.familyZh)},
        {QStringLiteral("formZh"), fromUtf8String(fuel.formZh)},
        {QStringLiteral("nameZh"), fromUtf8String(fuel.nameZh)},
        {QStringLiteral("heat"), fuel.heat},
        {QStringLiteral("criticality"), fuel.criticality},
        {QStringLiteral("intrinsicFlux"), fuel.intrinsicFlux},
        {QStringLiteral("selfPriming"), fuel.selfPriming},
    };
}

QJsonObject gridToJson(const Grid& grid)
{
    QJsonArray layers;
    for (int y = 0; y < grid.height(); ++y)
    {
        QJsonArray blocks;
        for (int z = 0; z < grid.depth(); ++z)
        {
            for (int x = 0; x < grid.width(); ++x)
            {
                if (grid.at(x, y, z).kind == BlockKind::Empty)
                {
                    continue;
                }
                blocks.append(blockToJson(grid, x, y, z));
            }
        }
        layers.append(QJsonObject{
            {QStringLiteral("y"), y},
            {QStringLiteral("blocks"), blocks},
        });
    }

    return {
        {QStringLiteral("coordinateSystem"), QString::fromUtf8("坐标与内部Grid一致：x 为横向，y 为垂直层高，z 为层内行；x/y/z 均从 0 开始；blocks 仅包含非空方块。")},
        {QStringLiteral("layers"), layers},
    };
}

QJsonDocument validationResultToJsonDocument(const Grid& grid, const ReactorValidationReport& report)
{
    QJsonArray issues;
    for (const ReactorValidationIssue& issue : report.issues)
    {
        QString severity = QStringLiteral("unknown");
        if (issue.severity == ReactorValidationSeverity::Error)
        {
            severity = QStringLiteral("error");
        }
        else if (issue.severity == ReactorValidationSeverity::Warning)
        {
            severity = QStringLiteral("warning");
        }
        issues.append(QJsonObject{
            {QStringLiteral("severity"), severity},
            {QStringLiteral("message"), fromUtf8String(issue.message)},
            {QStringLiteral("positions"), positionsToJson(issue.positions)},
        });
    }

    const int errorCount = report.errorCount();
    const int warningCount = report.warningCount();
    const QString conclusionStatus = report.operable
        ? (warningCount > 0 ? QStringLiteral("passWithWarnings") : QStringLiteral("pass"))
        : QStringLiteral("fail");
    const QString conclusionSummary = report.operable && warningCount > 0
        ? QStringLiteral("反应堆可正常运行，但存在不影响安全运行的无效散热器。")
        : (report.operable ? QStringLiteral("反应堆可正常运行。") : QStringLiteral("反应堆无法正常运行。"));
    const QJsonObject conclusion{
        {QStringLiteral("operable"), report.operable},
        {QStringLiteral("status"), conclusionStatus},
        {QStringLiteral("summary"), conclusionSummary},
        {QStringLiteral("issueCount"), static_cast<int>(report.issues.size())},
        {QStringLiteral("errorCount"), errorCount},
        {QStringLiteral("warningCount"), warningCount},
    };
    const QJsonObject document{
        {QStringLiteral("schema"), QStringLiteral("nuclearcraft-fission-reactor-validation-result")},
        {QStringLiteral("inputMode"), QStringLiteral("manualSimulation")},
        {QStringLiteral("conclusion"), conclusion},
        {QStringLiteral("issues"), issues},
        {QStringLiteral("internalSize"), sizeToJson(grid)},
        {QStringLiteral("externalSize"), fullSizeToJson(grid)},
        {QStringLiteral("grid"), gridToJson(grid)},
    };
    return QJsonDocument(document);
}

} // namespace ncfr
