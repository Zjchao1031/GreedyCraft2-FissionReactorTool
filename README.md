# GreedyCraft2-FissionReactorOptimizer

GreedyCraft2-FissionReactorOptimizer 是一个面向 GreedyCraft 2 中 NuclearCraft 固体裂变反应堆的 Qt 桌面工具。它内置燃料、散热器、减速剂、反射器、中子源、中子防护屏和辐照器配方数据，既可以自动生成可运行的反应堆布局，也可以手动搭建三维反应堆并检查其能否安全运行。

程序读取内置的 GreedyCraft 2 / NuclearCraft 配置数据，并在生成或验证时模拟燃料临界、中子通量、发热、散热、散热器摆放规则、发热集群连通性、燃料单元端口、辐照器端口和通风口等结构要求。

## 主要功能

### 反应堆生成

- **普通模式**：支持 1、2、4 个燃料单元，可分别选择具体燃料。
- **量产模式**：选择两种非自启动燃料，并指定燃料单元阵列的长、宽、高；每个轴支持 2～32 个燃料单元。
- **辐照结构**：固定 5 个燃料单元和 1 个中心裂变中子辐照器，并选择辐照配方。
- 生成前可以多选减速剂和中子反射器，搜索器会从允许的材料中选择实际使用的方块。
- 自动计算非自启动燃料所需的外壁中子源数量、方向和点火传播路径。
- 生成过程在后台线程执行，界面会显示进度，并支持取消长时间搜索。
- 普通模式和辐照结构生成完成后，可以点击燃料单元查看可替换燃料，并重新验证替换后的反应堆。
- 使用二维分层视图展示三维结构，可切换层数并查看方块图例。
- 可将完整生成结果导出为 JSON。

### 反应堆模拟

- 根据指定尺寸创建带完整外壳的反应堆框架，框架尺寸可独立设置长（x）、高（y）、宽（z）。
- 方块栏按燃料单元、散热器、减速剂、反射器、中子防护屏、辐照器、导体和外壳分类。
- 支持按名称关键字模糊搜索方块。
- 在二维分层网格中，按住鼠标左键拖动可批量放置当前方块，按住鼠标右键拖动可恢复为内部空位或外壳。
- 外壳专用方块只能放在框架表面；内部功能方块只能放在反应堆内部。
- “开始验证”会检查结构是否完整、燃料能否运行、通量是否安全、散热是否充足以及发热集群是否连接到外壳。
- 验证结果会列出错误或警告，并给出最多前 5 个错误位置；不影响安全运行的无效散热器会作为警告显示。
- 可将手搭布局和验证结论导出为 JSON。

优化器使用启发式搜索、分层激活、散热扩展和局部改良等策略。目标是生成实用且可运行的方案，但不会证明结果为全局最优。

## 使用流程

### 1. 设置反应堆最大尺寸

在主界面设置长（x）、高（y）、宽（z）的最大尺寸。每个轴支持 3～64 格，默认值为 64；这里的尺寸包含最外层的反应堆外壳。

设置完成后选择：

- **裂变反应堆生成**：进入自动生成页面。
- **裂变反应堆模拟**：进入手搭布局和验证页面。

### 2. 生成反应堆

“裂变反应堆生成”页面提供“普通结构生成”和“辐照结构生成”两个区域。

普通结构生成：

1. 在“普通模式”和“量产模式”之间选择生成方式。
2. 普通模式选择 1、2 或 4 个燃料单元，并为每个单元选择燃料。
3. 量产模式选择两种燃料，并填写燃料单元阵列的长、宽、高。
4. 在材料设置中至少选择一个减速剂和一个中子反射器。
5. 点击“生成方案”。

辐照结构生成：

1. 选择 5 个燃料单元使用的燃料。
2. 选择中心辐照器配方。
3. 至少选择一个减速剂和一个中子反射器。
4. 点击“生成方案”。

生成过程中可以取消。若搜索已经取得部分结果，程序可能显示当前总散热量最高但尚未完成最终处理的布局；导出 JSON 时 `metrics.partialResult` 会标记该结果是否不完整。

生成完成后：

1. 使用“层”选择器查看不同高度的二维切面。
2. 查看图例，确认各类方块的位置。
3. 在普通模式或辐照结构中点击燃料方块，查看并尝试替换燃料候选。
4. 点击“将结果导出为JSON格式”保存方案。

量产模式暂不支持单格燃料替换。

### 3. 手动搭建并验证

1. 在“反应堆框架尺寸”中设置长（x）、高（y）、宽（z）。
2. 从“方块栏”选择类别，再选择具体方块；也可以使用搜索框按名称筛选。
3. 切换“二维分层框架”的层数，在目标层放置方块。
4. 按住左键拖动可连续放置方块，按住右键拖动可清除所选区域。
5. 点击“开始验证”检查反应堆。
6. 在验证结果窗口中点击“将结果导出为JSON格式”，可以保存布局和验证报告。

修改框架尺寸或点击“清空布局”会重建默认框架：外壳位置恢复为外壳方块，内部恢复为空。

## 运行与构建

项目使用 C++17、CMake 和 Qt Widgets：

- CMake 3.20 或更高版本
- 支持 C++17 的编译器
- Qt 6.9.1，且包含 `Widgets` 组件

`CMakeLists.txt` 当前严格要求 Qt 6.9.1：

```cmake
find_package(Qt6 6.9.1 EXACT REQUIRED COMPONENTS Widgets)
```

推荐使用 Qt Creator 的“Desktop Qt 6.9.1 MinGW 64-bit”套件打开 `CMakeLists.txt`。也可以在 PowerShell 中配置并构建：

```powershell
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH="C:\Qt\6.9.1\mingw_64"
cmake --build build
```

请将 `CMAKE_PREFIX_PATH` 替换为本机实际的 Qt 6.9.1 MinGW 安装目录。构建成功后，可执行文件名为 `fission_reactor_tool.exe`；静态核心库目标名为 `fission_reactor_core`。

## 数据来源

仓库中的 `NuclearCraft_FissionReactor_SourceData.xlsx` 是项目的数据审计表，源码中的 `src/Data.cpp` 由这份表格生成。工作簿包含以下工作表：

- `说明与来源`：数据口径、生成时间和来源文件说明。
- `固体裂变燃料`：TRISO、Oxide、Nitride、Zirconium Alloy、F4 五类燃料形态及其时间、发热、效率、临界、通量等参数。
- `散热器`：标准和动态注册散热器的冷却率与摆放规则。
- `减速剂`：通量因子和效率倍率。
- `反射器`：效率倍率和反射率。
- `中子源`：中子源效率。
- `中子防护屏`：每通量产热和效率倍率。
- `辐照器配方`：输入、输出、每通量产热和效率倍率。
- `配置映射`：NuclearCraft 配置项与表格字段的对应关系。

表格数据来自 NuclearCraft 源码、GreedyCraft 2 的 `nuclearcraft.cfg`、本地化文件，以及用于注册动态散热器的 CraftTweaker 脚本。当前口径不收录 IC2 Uranium、IC2 MOX、Yellorium/Blutonium 等兼容燃料。

## JSON 输出

生成结果和验证结果都会导出到程序可执行文件所在目录。文件按 `Result 0.json`、`Result 1.json` 或 `Validation Result 0.json` 的规则递增命名，不会覆盖已有文件。

### 生成结果

生成结果的 schema 为 `nuclearcraft-fission-reactor-result`，顶层结构如下：

```json
{
  "schema": "nuclearcraft-fission-reactor-result",
  "request": {},
  "internalSize": {},
  "externalSize": {},
  "metrics": {},
  "grid": {},
  "activation": {}
}
```

- `request.generationMode` 表示 `normal`、`massProduction` 或 `irradiator`。
- `request` 包含所选燃料、减速剂、反射器、来源数量；辐照结构还包含辐照配方，量产模式还包含阵列尺寸、燃料角色和点火模式。
- `metrics.coolingMargin`：冷却余量，单位 H/t。
- `metrics.usefulBlocks`：有效功能方块数量。
- `metrics.disconnectedFunctionalBlocks`：未接入发热集群的有效功能方块数量。
- `metrics.functionalIrradiators`：有效辐照器数量。
- `metrics.irradiatorFlux`：辐照器总通量。
- `metrics.requiredSourceCount`：所需中子源数量。
- `metrics.effectiveSourceCount`：有效中子源数量。
- `metrics.partialResult`：结果是否为未完成最终处理的临时方案。
- `activation` 仅在量产模式下输出，包含燃料数量、中子源目标、点火通道和外部中子源点火模式。

`grid.layers` 使用内部网格零基坐标，仅包含非空方块：

- `x`：横向坐标。
- `y`：垂直层高。
- `z`：层内行坐标。

边界坐标属于外壳，内部范围为 `1..内部尺寸`。

### 验证结果

手搭布局的 schema 为 `nuclearcraft-fission-reactor-validation-result`，主要字段包括：

- `inputMode`：固定为 `manualSimulation`。
- `conclusion.operable`：反应堆是否可以运行。
- `conclusion.status`：`pass`、`passWithWarnings` 或 `fail`。
- `conclusion.errorCount`、`conclusion.warningCount`：错误和警告数量。
- `issues`：每条问题的影响级别、消息和坐标列表。
- `internalSize`、`externalSize`：内部和完整框架尺寸。
- `grid`：完整手搭布局。

## 源码结构

- `src/main.cpp`：Qt 应用入口和程序元信息。
- `src/HomePageWidget.*`：主界面入口、最大尺寸设置和注意事项。
- `src/GenerationPageWidget.*`：普通、量产、辐照生成界面，分层显示和燃料替换。
- `src/GenerationProgressDialog.*`：生成进度和取消操作。
- `src/SimulationPageWidget.*`：手搭编辑器、方块栏和验证交互。
- `src/MainWindow.*`：页面切换、后台生成任务和生成结果导出。
- `src/ReactorGridWidget.*`：二维分层网格绘制、层切换和鼠标拖动。
- `src/ReactorValidation.*`：结构、运行状态和安全验证。
- `src/ReactorJsonExport.*`：方块、网格和验证结果 JSON 序列化。
- `src/ReactorMetrics.*`：生成结果指标统计。
- `src/Data.cpp`、`include/Data.h`：嵌入式 NuclearCraft / GreedyCraft 2 数据。
- `src/Grid.cpp`：三维网格、坐标和方块类型工具。
- `src/Rule.cpp`：散热器摆放规则解析和校验。
- `src/Simulator.cpp`：通量、发热、冷却、功能块和集群连通性模拟。
- `src/FuelPlacementPrefilter.cpp`：燃料关系预筛选。
- `src/Optimizer*.cpp`：普通结构、量产结构、辐照结构、散热扩展、导体桥接和局部改良。
- `src/Perf.*`：Debug 构建下的性能统计和日志。

## 当前限制

- 量产模式目前只支持两种非自启动燃料，尚不支持自启动燃料组合。
- 量产模式不支持生成后的单格燃料替换。
- 普通单燃料生成和辐照结构生成本身包含输入预检；部分高发热组合会被直接判定为不适合自动生成。
- 自动生成使用启发式搜索，不保证体积最小、材料最少或收益全局最优。
- 数据口径绑定当前 GreedyCraft 2 配置和脚本；整合包配置变化后，需要同步更新数据表和 `src/Data.cpp`。
- 程序中的“任意中子源”表示需要一个能指向对应燃料的外壁中子源，实际搭建时仍需使用可用的 NuclearCraft 中子源方块。

## License

本项目使用 MIT License。你可以自由使用、修改、发布和分发本项目代码，但需要保留原始版权声明和许可证文本。
