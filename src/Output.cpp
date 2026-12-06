#include "Output.h"

#include "Grid.h"

#include <ostream>

namespace ncfr {

void printResult(std::ostream& os, const OptimizationResult& result) {
    const int fuelCellCount = result.request.massProduction.has_value()
        ? result.request.massProduction->cellCount()
        : static_cast<int>(result.request.fuelIndices.size());
    os << "燃料单元数量: " << fuelCellCount << '\n';
    os << "中子源数量: " << result.requiredSourceCount << '\n';
    os << "有效中子源数量: " << result.effectiveSourceCount << '\n';
    os << "总体冷却余量: " << result.coolingMargin << " H/t\n";
    os << "断开功能块: " << result.disconnectedFunctionalBlocks << '\n';
    os << "有效辐照仓: " << result.functionalIrradiators << '\n';
    os << "辐照仓总通量: " << result.irradiatorFlux << '\n';
    os << "输出层数: " << result.grid.height() << '\n';

    for (int y = 0; y < result.grid.height(); ++y) {
        os << "第 " << (y + 1) << " 层 (y=" << y << "):\n";
        for (int z = 0; z < result.grid.depth(); ++z) {
            for (int x = 0; x < result.grid.width(); ++x) {
                if (x > 0) {
                    os << '\t';
                }
                os << blockDisplayName(result.grid.at(x, y, z));
            }
            os << '\n';
        }
    }
}

} // namespace ncfr
