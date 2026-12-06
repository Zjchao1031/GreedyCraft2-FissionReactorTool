#pragma once

#include "Grid.h"
#include "ReactorValidation.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

namespace ncfr {

QString blockKindKey(BlockKind kind);
QJsonObject fuelToJson(int fuelIndex);
QJsonObject gridToJson(const Grid& grid);
QJsonDocument validationResultToJsonDocument(const Grid& grid, const ReactorValidationReport& report);

} // namespace ncfr
