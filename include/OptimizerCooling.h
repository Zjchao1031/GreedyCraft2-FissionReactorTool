#pragma once

#include "OptimizerTypes.h"

#include <functional>

namespace ncfr::optimizer_detail {

using CoolingExpansionStateValidator =
    std::function<bool(const Grid&, const FuelSimulation&)>;
using CoolingExpansionProgressCallback =
    std::function<void(const Grid&, const FuelSimulation&)>;

Grid expandCooling(Grid grid, const BuildRequest& request,
                   const std::vector<int>& sourceDirections,
                   const std::vector<FuelLineSpec>& fuelLines,
                   const std::atomic_bool* cancelRequested,
                   const CoolingExpansionOptions& options);
Grid expandCoolingWithPreserver(
    Grid grid, const std::function<bool(Grid&)>& preserveGrid,
    const std::atomic_bool* cancelRequested,
    const CoolingExpansionOptions& options,
    bool allowDisconnectedFunctionalBlocks = false,
    CoolingValidationPolicy coolingPolicy =
        CoolingValidationPolicy::PerCluster,
    const CoolingExpansionStateValidator& stateValidator = {},
    const CoolingExpansionProgressCallback& progressCallback = {});

} // namespace ncfr::optimizer_detail
