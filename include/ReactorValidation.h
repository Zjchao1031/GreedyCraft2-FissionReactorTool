#pragma once

#include "Grid.h"

#include <string>
#include <vector>

namespace ncfr {

enum class ReactorValidationSeverity
{
    Warning,
    Error,
};

struct ReactorValidationIssue
{
    ReactorValidationSeverity severity = ReactorValidationSeverity::Error;
    std::string message;
    std::vector<Pos> positions;
};

struct ReactorValidationReport
{
    bool operable = false;
    std::vector<ReactorValidationIssue> issues;

    [[nodiscard]] int errorCount() const noexcept;
    [[nodiscard]] int warningCount() const noexcept;
};

[[nodiscard]] ReactorValidationReport validateReactorForOperation(const Grid& grid);

} // namespace ncfr
