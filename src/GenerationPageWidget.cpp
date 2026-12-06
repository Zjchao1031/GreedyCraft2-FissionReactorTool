#include "GenerationPageWidget.h"

#include "Data.h"
#include "FuelSpecialCases.h"
#include "NumericSpinBox.h"
#include "ReactorAssembly.h"
#include "ReactorGridWidget.h"
#include "ReactorMetrics.h"
#include "Simulator.h"

#include <QAbstractItemView>
#include <QComboBox>
#include <QEvent>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QList>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPair>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QStringList>
#include <QStyle>
#include <QStyleOptionComboBox>
#include <QStylePainter>
#include <QTimer>
#include <QVariant>
#include <QVBoxLayout>

#include <algorithm>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

namespace {

QString fromUtf8String(const std::string& text)
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

QComboBox* createFuelCountCombo(QWidget* parent, const std::vector<int>& counts)
{
    auto* combo = new QComboBox(parent);
    for (int count : counts)
    {
        combo->addItem(QString::number(count), count);
    }
    combo->setMinimumWidth(84);
    return combo;
}

QSpinBox* createMassDimensionSpinBox(QWidget* parent, int maximum)
{
    auto* spinBox = new NumericSpinBox(parent);
    spinBox->setRange(ncfr::kMassProductionMinCellsPerAxis, maximum);
    spinBox->setValue(3);
    spinBox->setMinimumWidth(72);
    spinBox->setAlignment(Qt::AlignCenter);
    return spinBox;
}

QWidget* createLegendItem(const QString& text, const QColor& color, QWidget* parent)
{
    auto* item = new QWidget(parent);
    auto* layout = new QHBoxLayout(item);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    auto* swatch = new QFrame(item);
    swatch->setFixedSize(18, 18);
    swatch->setFrameShape(QFrame::Box);
    swatch->setStyleSheet(QStringLiteral("background:%1; border:1px solid #4b5563;").arg(color.name()));

    auto* label = new QLabel(text, item);
    label->setMinimumWidth(56);

    layout->addWidget(swatch);
    layout->addWidget(label);
    return item;
}

QString replacementFailureMessage(const QString& reason)
{
    return QString::fromUtf8("此燃料无法满足反应堆运行要求！原因：\n%1").arg(reason);
}

class CheckedComboBox final : public QComboBox
{
public:
    explicit CheckedComboBox(QWidget* parent = nullptr) : QComboBox(parent)
    {
        auto* itemModel = new QStandardItemModel(this);
        setModel(itemModel);
        setInsertPolicy(QComboBox::NoInsert);
        view()->setSelectionMode(QAbstractItemView::NoSelection);
        view()->viewport()->installEventFilter(this);

        connect(itemModel, &QStandardItemModel::itemChanged, this, [this]() {
            updateSummaryText();
        });
        connect(this, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() {
            QTimer::singleShot(0, this, [this]() {
                updateSummaryText();
            });
        });
        updateSummaryText();
    }

    void addCheckedItem(const QString& text, int value, const QString& toolTip)
    {
        auto* item = new QStandardItem(text);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        item->setData(value, Qt::UserRole);
        item->setToolTip(toolTip);
        item->setCheckState(Qt::Checked);
        checkedModel()->appendRow(item);
        updateSummaryText();
    }

    std::vector<int> checkedValues() const
    {
        std::vector<int> values;
        const QStandardItemModel* itemModel = checkedModel();
        values.reserve(static_cast<size_t>(itemModel->rowCount()));
        for (int row = 0; row < itemModel->rowCount(); ++row)
        {
            const QStandardItem* item = itemModel->item(row);
            if (item == nullptr || item->checkState() != Qt::Checked)
            {
                continue;
            }

            bool ok = false;
            const int value = item->data(Qt::UserRole).toInt(&ok);
            if (ok)
            {
                values.push_back(value);
            }
        }
        return values;
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == view()->viewport() && event->type() == QEvent::MouseButtonRelease)
        {
            auto* mouseEvent = static_cast<QMouseEvent*>(event);
            if (mouseEvent->button() != Qt::LeftButton)
            {
                return QComboBox::eventFilter(watched, event);
            }

            const QModelIndex index = view()->indexAt(mouseEvent->pos());
            QStandardItem* item = index.isValid() ? checkedModel()->itemFromIndex(index) : nullptr;
            if (item != nullptr)
            {
                item->setCheckState(item->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked);
                updateSummaryText();
            }
            return true;
        }
        return QComboBox::eventFilter(watched, event);
    }

    void paintEvent(QPaintEvent*) override
    {
        QStylePainter painter(this);
        QStyleOptionComboBox option;
        initStyleOption(&option);
        option.currentText = summaryText_;
        painter.drawComplexControl(QStyle::CC_ComboBox, option);
        painter.drawControl(QStyle::CE_ComboBoxLabel, option);
    }

    void hidePopup() override
    {
        if (view() != nullptr && view()->underMouse())
        {
            return;
        }
        QComboBox::hidePopup();
    }

private:
    QStandardItemModel* checkedModel() const
    {
        return static_cast<QStandardItemModel*>(model());
    }

    void updateSummaryText()
    {
        const QStandardItemModel* itemModel = checkedModel();
        int checkedCount = 0;
        QStringList checkedNames;
        for (int row = 0; row < itemModel->rowCount(); ++row)
        {
            const QStandardItem* item = itemModel->item(row);
            if (item != nullptr && item->checkState() == Qt::Checked)
            {
                ++checkedCount;
                checkedNames << item->text();
            }
        }

        const int total = itemModel->rowCount();
        QString summary;
        if (checkedCount <= 0)
        {
            summary = QString::fromUtf8("未选择");
        }
        else if (checkedCount == total)
        {
            summary = QString::fromUtf8("全部");
        }
        else
        {
            summary = QString::fromUtf8("%1/%2 已选").arg(checkedCount).arg(total);
        }
        summaryText_ = summary;
        setToolTip(checkedNames.isEmpty() ? summary : checkedNames.join(QString::fromUtf8("\n")));
        update();
    }

    QString summaryText_;
};

std::vector<int> checkedComboValues(const QComboBox* combo)
{
    const auto* checkedCombo = dynamic_cast<const CheckedComboBox*>(combo);
    return checkedCombo == nullptr ? std::vector<int>{} : checkedCombo->checkedValues();
}

QString simulationFailureReason(const ncfr::BuildRequest& request, const ncfr::Grid& grid, const ncfr::FuelSimulation& sim)
{
    QStringList reasons;

    if (sim.fuelCells <= 0)
    {
        reasons << QString::fromUtf8("未检测到可运行的燃料单元。");
    }
    else if (sim.runningCells < sim.fuelCells)
    {
        reasons << QString::fromUtf8("有燃料单元未达到临界或未能运行（运行 %1/%2）。")
                       .arg(sim.runningCells)
                       .arg(sim.fuelCells);
    }

    const ncfr::WallConnectionResult wall = ncfr::evaluateHeatingClusterWallConnections(grid, sim);
    if (wall.disconnectedHeatingClusters > 0)
    {
        reasons << QString::fromUtf8("存在未连接到外壳的发热集群（%1 个）。")
                       .arg(wall.disconnectedHeatingClusters);
    }

    if (request.fuelIndices.size() == 5 && !ncfr::hasOverallCoolingMargin(sim))
    {
        reasons << QString::fromUtf8("总体散热余量不足（总体散热余量 %1 H/t）。")
                       .arg(static_cast<qlonglong>(ncfr::overallCoolingMargin(sim)));
    }
    else if (request.fuelIndices.size() != 5 && sim.minClusterMargin < 0)
    {
        reasons << QString::fromUtf8("散热余量不足（最小散热余量 %1 H/t）。")
                       .arg(static_cast<qlonglong>(sim.minClusterMargin));
    }

    if (sim.disconnectedFunctionalBlocks > 0)
    {
        reasons << QString::fromUtf8("存在未接入发热集群的有效功能块（%1 个）。")
                       .arg(sim.disconnectedFunctionalBlocks);
    }

    if (ncfr::hasInvalidSinks(grid, sim))
    {
        reasons << QString::fromUtf8("存在不满足放置规则的散热器。");
    }

    if (sim.fluxByIndex.size() < static_cast<size_t>(grid.volume()) || sim.functionalCells.size() < static_cast<size_t>(grid.volume()))
    {
        reasons << QString::fromUtf8("模拟结果不完整，无法确认所有燃料单元的通量状态。");
    }
    else
    {
        int unsafeFluxCells = 0;
        QStringList examples;
        for (const ncfr::Pos& pos : grid.interiorPositions())
        {
            const int idx = grid.index(pos.x, pos.y, pos.z);
            const ncfr::Block& block = grid.atIndex(idx);
            if (block.kind != ncfr::BlockKind::FuelCell || block.type < 0 || block.type >= static_cast<int>(ncfr::fuels().size()))
            {
                continue;
            }

            const ncfr::Fuel& fuel = ncfr::fuels().at(static_cast<size_t>(block.type));
            const double flux = sim.fluxByIndex.at(static_cast<size_t>(idx));
            const double limit = 2.0 * fuel.criticality;
            if (flux > limit + 1e-9)
            {
                ++unsafeFluxCells;
                if (examples.size() < 3)
                {
                    examples << QString::fromUtf8("%1 @ x=%2, y=%3, z=%4：通量 %5 > 上限 %6")
                                    .arg(fromUtf8String(fuel.nameZh))
                                    .arg(pos.x)
                                    .arg(pos.y)
                                    .arg(pos.z)
                                    .arg(flux, 0, 'f', 0)
                                    .arg(limit, 0, 'f', 0);
                }
            }
        }
        if (unsafeFluxCells > 0)
        {
            QString reason = QString::fromUtf8("中子通量超过 2 倍临界因子的安全上限（%1 个燃料单元）。")
                                 .arg(unsafeFluxCells);
            if (!examples.isEmpty())
            {
                reason += QString::fromUtf8("\n") + examples.join(QString::fromUtf8("\n"));
            }
            reasons << reason;
        }
    }

    const bool usesOverallCooling = request.fuelIndices.size() == 5;
    const bool operating = usesOverallCooling ? ncfr::isOverallCoolingOperatingSimulation(grid, sim) : sim.compatible;
    if (reasons.isEmpty() && !operating)
    {
        reasons << QString::fromUtf8("模拟结果不满足反应堆兼容运行判定。");
    }
    if (reasons.isEmpty())
    {
        reasons << QString::fromUtf8("模拟结果不满足安全运行判定。");
    }

    return reasons.join(QString::fromUtf8("\n"));
}

void clearLayout(QLayout* layout)
{
    while (QLayoutItem* item = layout->takeAt(0))
    {
        if (QWidget* widget = item->widget())
        {
            widget->deleteLater();
        }
        delete item;
    }
}

QStringList fuelFamilies()
{
    QStringList families;
    std::set<std::string> seen;
    for (const ncfr::Fuel& fuel : ncfr::fuels())
    {
        if (seen.insert(fuel.familyZh).second)
        {
            families << fromUtf8String(fuel.familyZh);
        }
    }
    return families;
}

} // namespace

GenerationPageWidget::GenerationPageWidget(ncfr::ReactorSizeLimits maximumSize, QWidget* parent)
    : QWidget(parent),
      maximumSize_(maximumSize)
{
    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(12, 12, 12, 12);
    rootLayout->setSpacing(10);

    auto* headerLayout = new QHBoxLayout();
    backButton_ = new QPushButton(QString::fromUtf8("返回首页"), this);
    backButton_->setMinimumWidth(110);
    headerLayout->addWidget(backButton_);

    auto* titleLabel = new QLabel(QString::fromUtf8("裂变反应堆生成"), this);
    titleLabel->setStyleSheet(QStringLiteral("font-size: 18px; font-weight: 600;"));
    headerLayout->addWidget(titleLabel);
    headerLayout->addStretch(1);
    rootLayout->addLayout(headerLayout);

    rootLayout->addWidget(createInputPanel());
    rootLayout->addWidget(createGridPanel(), 1);

    connect(backButton_, &QPushButton::clicked, this, &GenerationPageWidget::backRequested);
    connect(exportJsonButton_, &QPushButton::clicked, this, &GenerationPageWidget::exportRequested);
    connect(layerSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int layer) {
        showLayer(layer - 1);
    });
    connect(gridWidget_, &ReactorGridWidget::fuelCellClicked, this, [this](int x, int y, int z, int index) {
        showFuelReplacementCandidates(x, y, z, index);
    });

    clearResult();
}

GenerationPageWidget::~GenerationPageWidget()
{
    if (gridWidget_ != nullptr)
    {
        gridWidget_->setGrid(nullptr);
    }
}

const ncfr::OptimizationResult* GenerationPageWidget::currentResult() const noexcept
{
    return currentResult_.has_value() ? &*currentResult_ : nullptr;
}

void GenerationPageWidget::showResult(ncfr::OptimizationResult result)
{
    currentResult_ = std::move(result);
    updateResultView();
}

void GenerationPageWidget::clearResult()
{
    currentResult_.reset();
    hideFuelReplacementPanel();
    exportJsonButton_->setEnabled(false);
    layerSpin_->setEnabled(false);
    layerSpin_->setRange(1, 1);
    gridWidget_->setGrid(nullptr);
}

void GenerationPageWidget::setGenerationBusy(bool busy)
{
    backButton_->setEnabled(!busy);
    setGenerationButtonsEnabled(!busy);
    exportJsonButton_->setEnabled(!busy && currentResult_.has_value());
}

QWidget* GenerationPageWidget::createInputPanel()
{
    auto* panel = new QWidget(this);
    auto* rootLayout = new QVBoxLayout(panel);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(10);

    auto* inputLayout = new QHBoxLayout();
    inputLayout->setSpacing(10);
    inputLayout->addWidget(createFuelInputPanel(QString::fromUtf8("普通结构生成"), normalInput_, panel, {1, 2, 4}, 0, true));
    inputLayout->addWidget(createFuelInputPanel(QString::fromUtf8("辐照结构生成"), irradiatorInput_, panel, {}, 5));
    rootLayout->addLayout(inputLayout);

    auto* exportLayout = new QHBoxLayout();
    exportLayout->addStretch(1);
    exportJsonButton_ = new QPushButton(QString::fromUtf8("将结果导出为JSON格式"), panel);
    exportJsonButton_->setMinimumWidth(180);
    exportJsonButton_->setEnabled(false);
    exportLayout->addWidget(exportJsonButton_);
    rootLayout->addLayout(exportLayout);

    rebuildFuelRows(normalInput_);
    rebuildFuelRows(irradiatorInput_);
    return panel;
}

QWidget* GenerationPageWidget::createFuelInputPanel(const QString& title, FuelInputControls& controls, QWidget* parent, const std::vector<int>& selectableFuelCounts, int fixedFuelCellCount, bool supportsGenerationModes)
{
    auto* group = new QGroupBox(title, parent);
    auto* rootLayout = new QVBoxLayout(group);
    rootLayout->setSpacing(8);

    controls.fixedFuelCellCount = fixedFuelCellCount;
    controls.generationMode = NormalGenerationMode::Normal;
    controls.normalModeRadio = nullptr;
    controls.massModeRadio = nullptr;
    controls.normalModePanel = nullptr;
    controls.massModePanel = nullptr;
    controls.massFuelFamilyCombo = nullptr;
    controls.massFuelCombo = nullptr;
    controls.massFuelFamilyCombo2 = nullptr;
    controls.massFuelCombo2 = nullptr;
    controls.massLengthSpin = nullptr;
    controls.massWidthSpin = nullptr;
    controls.massHeightSpin = nullptr;
    controls.irradiatorRecipeCombo = nullptr;
    controls.moderatorTypeCombo = nullptr;
    controls.reflectorTypeCombo = nullptr;

    auto* topLayout = new QHBoxLayout();
    if (supportsGenerationModes)
    {
        controls.normalModeRadio = new QRadioButton(QString::fromUtf8("普通模式"), group);
        controls.massModeRadio = new QRadioButton(QString::fromUtf8("量产模式"), group);
        controls.normalModeRadio->setChecked(true);
        topLayout->addWidget(controls.normalModeRadio);
        topLayout->addWidget(controls.massModeRadio);
    }
    else
    {
        topLayout->addWidget(new QLabel(QString::fromUtf8("燃料单元"), group));
        if (fixedFuelCellCount > 0)
        {
            auto* countLabel = new QLabel(QString::number(fixedFuelCellCount), group);
            countLabel->setMinimumWidth(84);
            topLayout->addWidget(countLabel);
        }
        else
        {
            controls.fuelCellCountCombo = createFuelCountCombo(group, selectableFuelCounts);
            topLayout->addWidget(controls.fuelCellCountCombo);
            FuelInputControls* controlsPtr = &controls;
            connect(controls.fuelCellCountCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, controlsPtr]() {
                rebuildFuelRows(*controlsPtr);
            });
        }
    }
    topLayout->addStretch(1);

    controls.generateButton = new QPushButton(QString::fromUtf8("生成方案"), group);
    controls.generateButton->setMinimumWidth(112);
    topLayout->addWidget(controls.generateButton);
    rootLayout->addLayout(topLayout);

    auto* materialGroup = new QGroupBox(fixedFuelCellCount == 5 ? QString::fromUtf8("辐照设置") : QString::fromUtf8("材料设置"), group);
    auto* materialLayout = new QVBoxLayout(materialGroup);
    materialLayout->setSpacing(6);

    if (fixedFuelCellCount == 5)
    {
        auto* recipeRow = new QWidget(materialGroup);
        auto* recipeLayout = new QHBoxLayout(recipeRow);
        recipeLayout->setContentsMargins(0, 0, 0, 0);
        recipeLayout->setSpacing(6);
        auto* recipeCombo = new QComboBox(recipeRow);
        recipeCombo->setMinimumWidth(320);
        for (int i = 0; i < static_cast<int>(ncfr::irradiatorRecipeTypes().size()); ++i)
        {
            const ncfr::IrradiatorRecipeType& recipe = ncfr::irradiatorRecipeTypes().at(static_cast<size_t>(i));
            recipeCombo->addItem(fromUtf8String(recipe.nameZh), i);
            recipeCombo->setItemData(i, QString::fromUtf8("英文：%1\n输入：%2\n输出：%3\n产热/通量：%4")
                                           .arg(fromUtf8String(recipe.nameEn))
                                           .arg(fromUtf8String(recipe.inputName))
                                           .arg(fromUtf8String(recipe.outputName))
                                           .arg(recipe.heatPerFlux, 0, 'f', 2),
                                     Qt::ToolTipRole);
        }
        const int defaultRecipeIndex = ncfr::defaultIrradiatorRecipeIndex();
        if (defaultRecipeIndex >= 0 && defaultRecipeIndex < recipeCombo->count())
        {
            recipeCombo->setCurrentIndex(defaultRecipeIndex);
        }
        recipeLayout->addWidget(new QLabel(QString::fromUtf8("辐照配方"), recipeRow));
        recipeLayout->addWidget(recipeCombo, 1);
        materialLayout->addWidget(recipeRow);
        controls.irradiatorRecipeCombo = recipeCombo;
    }

    auto* reflectorRow = new QWidget(materialGroup);
    auto* reflectorLayout = new QHBoxLayout(reflectorRow);
    reflectorLayout->setContentsMargins(0, 0, 0, 0);
    reflectorLayout->setSpacing(6);
    auto* reflectorCombo = new CheckedComboBox(reflectorRow);
    reflectorCombo->setMinimumWidth(320);
    for (int i = 0; i < static_cast<int>(ncfr::reflectorTypes().size()); ++i)
    {
        const ncfr::ReflectorType& reflector = ncfr::reflectorTypes().at(static_cast<size_t>(i));
        reflectorCombo->addCheckedItem(fromUtf8String(reflector.nameZh), i, QString::fromUtf8("英文：%1\n反射率：%2")
                                                                                .arg(fromUtf8String(reflector.nameEn))
                                                                                .arg(reflector.reflectivity, 0, 'f', 2));
    }
    reflectorLayout->addWidget(new QLabel(QString::fromUtf8("中子反射器"), reflectorRow));
    reflectorLayout->addWidget(reflectorCombo, 1);
    materialLayout->addWidget(reflectorRow);
    controls.reflectorTypeCombo = reflectorCombo;

    auto* moderatorRow = new QWidget(materialGroup);
    auto* moderatorLayout = new QHBoxLayout(moderatorRow);
    moderatorLayout->setContentsMargins(0, 0, 0, 0);
    moderatorLayout->setSpacing(6);
    auto* moderatorCombo = new CheckedComboBox(moderatorRow);
    moderatorCombo->setMinimumWidth(320);
    for (int i = 0; i < static_cast<int>(ncfr::moderatorTypes().size()); ++i)
    {
        const ncfr::ModeratorType& moderator = ncfr::moderatorTypes().at(static_cast<size_t>(i));
        moderatorCombo->addCheckedItem(fromUtf8String(moderator.nameZh), i, QString::fromUtf8("英文：%1\n中子通量：%2")
                                                                                 .arg(fromUtf8String(moderator.nameEn))
                                                                                 .arg(moderator.fluxFactor));
    }
    moderatorLayout->addWidget(new QLabel(QString::fromUtf8("减速剂"), moderatorRow));
    moderatorLayout->addWidget(moderatorCombo, 1);
    materialLayout->addWidget(moderatorRow);
    controls.moderatorTypeCombo = moderatorCombo;

    rootLayout->addWidget(materialGroup);

    if (supportsGenerationModes)
    {
        controls.normalModePanel = new QWidget(group);
        auto* normalModeLayout = new QVBoxLayout(controls.normalModePanel);
        normalModeLayout->setContentsMargins(0, 0, 0, 0);
        normalModeLayout->setSpacing(8);

        auto* countLayout = new QHBoxLayout();
        countLayout->addWidget(new QLabel(QString::fromUtf8("燃料单元"), controls.normalModePanel));
        controls.fuelCellCountCombo = createFuelCountCombo(controls.normalModePanel, selectableFuelCounts);
        countLayout->addWidget(controls.fuelCellCountCombo);
        countLayout->addStretch(1);
        normalModeLayout->addLayout(countLayout);

        auto* fuelGroup = new QGroupBox(QString::fromUtf8("燃料单元"), controls.normalModePanel);
        controls.fuelRowsLayout = new QVBoxLayout(fuelGroup);
        controls.fuelRowsLayout->setSpacing(6);
        normalModeLayout->addWidget(fuelGroup);
        rootLayout->addWidget(controls.normalModePanel);

        FuelInputControls* countControlsPtr = &controls;
        connect(controls.fuelCellCountCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, countControlsPtr]() {
            rebuildFuelRows(*countControlsPtr);
        });

        controls.massModePanel = new QWidget(group);
        auto* massModeLayout = new QVBoxLayout(controls.massModePanel);
        massModeLayout->setContentsMargins(0, 0, 0, 0);
        massModeLayout->setSpacing(8);

        auto* massFuelGroup = new QGroupBox(QString::fromUtf8("量产燃料"), controls.massModePanel);
        auto* massFuelLayout = new QVBoxLayout(massFuelGroup);
        massFuelLayout->setContentsMargins(10, 6, 10, 6);
        massFuelLayout->setSpacing(6);

        auto* firstFuelRow = new QHBoxLayout();
        controls.massFuelFamilyCombo = new QComboBox(massFuelGroup);
        controls.massFuelFamilyCombo->addItems(fuelFamilies());
        controls.massFuelFamilyCombo->setMinimumWidth(112);
        controls.massFuelCombo = new QComboBox(massFuelGroup);
        controls.massFuelCombo->setMinimumWidth(260);
        firstFuelRow->addWidget(new QLabel(QString::fromUtf8("燃料 1"), massFuelGroup));
        firstFuelRow->addWidget(controls.massFuelFamilyCombo);
        firstFuelRow->addWidget(controls.massFuelCombo, 1);
        massFuelLayout->addLayout(firstFuelRow);

        auto* secondFuelRow = new QHBoxLayout();
        controls.massFuelFamilyCombo2 = new QComboBox(massFuelGroup);
        controls.massFuelFamilyCombo2->addItems(fuelFamilies());
        controls.massFuelFamilyCombo2->setMinimumWidth(112);
        controls.massFuelCombo2 = new QComboBox(massFuelGroup);
        controls.massFuelCombo2->setMinimumWidth(260);
        secondFuelRow->addWidget(new QLabel(QString::fromUtf8("燃料 2"), massFuelGroup));
        secondFuelRow->addWidget(controls.massFuelFamilyCombo2);
        secondFuelRow->addWidget(controls.massFuelCombo2, 1);
        massFuelLayout->addLayout(secondFuelRow);

        massModeLayout->addWidget(massFuelGroup);

        auto* massLayoutGroup = new QGroupBox(QString::fromUtf8("燃料单元布局"), controls.massModePanel);
        auto* massLayoutRow = new QHBoxLayout(massLayoutGroup);
        massLayoutRow->setContentsMargins(10, 6, 10, 6);
        massLayoutRow->setSpacing(6);
        auto* lengthLabel = new QLabel(QString::fromUtf8("长"), massLayoutGroup);
        auto* widthLabel = new QLabel(QString::fromUtf8("宽"), massLayoutGroup);
        auto* heightLabel = new QLabel(QString::fromUtf8("高"), massLayoutGroup);
        controls.massLengthSpin = createMassDimensionSpinBox(massLayoutGroup, ncfr::kMassProductionMaxCellsPerAxis);
        controls.massWidthSpin = createMassDimensionSpinBox(massLayoutGroup, ncfr::kMassProductionMaxCellsPerAxis);
        controls.massHeightSpin = createMassDimensionSpinBox(massLayoutGroup, ncfr::kMassProductionMaxHeightCells);
        massLayoutRow->addWidget(lengthLabel);
        massLayoutRow->addWidget(controls.massLengthSpin);
        massLayoutRow->addWidget(widthLabel);
        massLayoutRow->addWidget(controls.massWidthSpin);
        massLayoutRow->addWidget(heightLabel);
        massLayoutRow->addWidget(controls.massHeightSpin);
        massLayoutRow->addStretch(1);
        massModeLayout->addWidget(massLayoutGroup);

        rootLayout->addWidget(controls.massModePanel);

        FuelInputControls* modeControlsPtr = &controls;
        connect(controls.massFuelFamilyCombo, &QComboBox::currentTextChanged, this, [this, modeControlsPtr]() {
            updateMassFuelCombo(*modeControlsPtr);
        });
        connect(controls.massFuelFamilyCombo2, &QComboBox::currentTextChanged, this, [this, modeControlsPtr]() {
            updateMassFuelCombo(*modeControlsPtr);
        });
        if (controls.massFuelFamilyCombo->count() > 0)
        {
            controls.massFuelFamilyCombo->setCurrentIndex(0);
        }
        if (controls.massFuelFamilyCombo2->count() > 0)
        {
            controls.massFuelFamilyCombo2->setCurrentIndex(0);
        }
        updateMassFuelCombo(controls);

        connect(controls.normalModeRadio, &QRadioButton::toggled, this, [this, modeControlsPtr](bool checked) {
            if (checked)
            {
                updateNormalGenerationModeUi(*modeControlsPtr);
            }
        });
        connect(controls.massModeRadio, &QRadioButton::toggled, this, [this, modeControlsPtr](bool checked) {
            if (checked)
            {
                updateNormalGenerationModeUi(*modeControlsPtr);
            }
        });
        updateNormalGenerationModeUi(controls);
    }
    else
    {
        auto* fuelGroup = new QGroupBox(QString::fromUtf8("燃料单元"), group);
        controls.fuelRowsLayout = new QVBoxLayout(fuelGroup);
        controls.fuelRowsLayout->setSpacing(6);
        rootLayout->addWidget(fuelGroup);
    }

    FuelInputControls* controlsPtr = &controls;
    connect(controls.generateButton, &QPushButton::clicked, this, [this, controlsPtr]() {
        submitGeneration(*controlsPtr);
    });
    return group;
}

QWidget* GenerationPageWidget::createGridPanel()
{
    auto* group = new QGroupBox(QString::fromUtf8("二维分层方案"), this);
    auto* rootLayout = new QHBoxLayout(group);
    rootLayout->setSpacing(10);

    rootLayout->addWidget(createFuelReplacementPanel());

    auto* rightPanel = new QWidget(group);
    auto* layout = new QVBoxLayout(rightPanel);
    layout->setContentsMargins(0, 0, 0, 0);

    auto* topLayout = new QHBoxLayout();
    topLayout->addWidget(new QLabel(QString::fromUtf8("层"), group));
    layerSpin_ = new QSpinBox(group);
    layerSpin_->setRange(1, 1);
    layerSpin_->setEnabled(false);
    layerSpin_->setMinimumWidth(80);
    topLayout->addWidget(layerSpin_);
    topLayout->addStretch(1);
    layout->addLayout(topLayout);

    gridWidget_ = new ReactorGridWidget(group);
    layout->addWidget(gridWidget_, 1);
    layout->addWidget(createLegendPanel());

    rootLayout->addWidget(rightPanel, 1);
    return group;
}

QWidget* GenerationPageWidget::createFuelReplacementPanel()
{
    auto* group = new QGroupBox(QString::fromUtf8("可替换燃料"), this);
    auto* layout = new QVBoxLayout(group);
    layout->setSpacing(8);

    fuelReplacementTitle_ = new QLabel(QString::fromUtf8(""), group);
    fuelReplacementTitle_->setWordWrap(true);
    layout->addWidget(fuelReplacementTitle_);

    fuelReplacementList_ = new QListWidget(group);
    fuelReplacementList_->setSelectionMode(QAbstractItemView::SingleSelection);
    fuelReplacementList_->setMinimumWidth(260);
    layout->addWidget(fuelReplacementList_, 1);

    connect(fuelReplacementList_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        replaceSelectedFuel(item);
    });

    fuelReplacementPanel_ = group;
    fuelReplacementPanel_->hide();
    return group;
}

QWidget* GenerationPageWidget::createLegendPanel()
{
    auto* group = new QGroupBox(QString::fromUtf8("图例"), this);
    auto* layout = new QHBoxLayout(group);
    layout->setSpacing(12);

    const QList<QPair<QString, ncfr::BlockKind>> entries = {
        {QString::fromUtf8("空"), ncfr::BlockKind::Empty},
        {QString::fromUtf8("外壳"), ncfr::BlockKind::Casing},
        {QString::fromUtf8("控制器"), ncfr::BlockKind::Controller},
        {QString::fromUtf8("燃料单元端口"), ncfr::BlockKind::CellPort},
        {QString::fromUtf8("辐照器端口"), ncfr::BlockKind::IrradiatorPort},
        {QString::fromUtf8("通风口"), ncfr::BlockKind::VentIn},
        {QString::fromUtf8("中子源"), ncfr::BlockKind::Source},
        {QString::fromUtf8("燃料"), ncfr::BlockKind::FuelCell},
        {QString::fromUtf8("减速剂"), ncfr::BlockKind::Moderator},
        {QString::fromUtf8("反射器"), ncfr::BlockKind::Reflector},
        {QString::fromUtf8("裂变中子辐照器"), ncfr::BlockKind::Irradiator},
        {QString::fromUtf8("裂变反应堆导体"), ncfr::BlockKind::Conductor},
        {QString::fromUtf8("散热器"), ncfr::BlockKind::Sink},
    };

    for (const auto& entry : entries)
    {
        layout->addWidget(createLegendItem(entry.first, ReactorGridWidget::colorForKind(entry.second), group));
    }
    layout->addStretch(1);

    return group;
}

void GenerationPageWidget::rebuildFuelRows(FuelInputControls& controls)
{
    if (controls.fuelRowsLayout == nullptr)
    {
        return;
    }

    clearLayout(controls.fuelRowsLayout);
    controls.fuelFamilyCombos.clear();
    controls.fuelCombos.clear();

    const QStringList families = fuelFamilies();
    const int count = controls.fixedFuelCellCount > 0 ? controls.fixedFuelCellCount : (controls.fuelCellCountCombo != nullptr ? controls.fuelCellCountCombo->currentData().toInt() : 0);
    controls.fuelFamilyCombos.reserve(static_cast<size_t>(count));
    controls.fuelCombos.reserve(static_cast<size_t>(count));
    FuelInputControls* controlsPtr = &controls;
    for (int row = 0; row < count; ++row)
    {
        auto* rowWidget = new QWidget(this);
        auto* rowLayout = new QHBoxLayout(rowWidget);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(6);

        auto* familyCombo = new QComboBox(rowWidget);
        familyCombo->addItems(families);
        familyCombo->setMinimumWidth(92);

        auto* fuelCombo = new QComboBox(rowWidget);
        fuelCombo->setMinimumWidth(260);

        rowLayout->addWidget(new QLabel(QString::fromUtf8("燃料 %1").arg(row + 1), rowWidget));
        rowLayout->addWidget(familyCombo);
        rowLayout->addWidget(fuelCombo, 1);
        controls.fuelRowsLayout->addWidget(rowWidget);

        controls.fuelFamilyCombos.push_back(familyCombo);
        controls.fuelCombos.push_back(fuelCombo);
        connect(familyCombo, &QComboBox::currentTextChanged, this, [this, controlsPtr, row]() {
            updateFuelComboForRow(*controlsPtr, row);
        });
        if (!families.isEmpty())
        {
            familyCombo->setCurrentIndex(row % families.size());
        }
        updateFuelComboForRow(controls, row);
    }
    controls.fuelRowsLayout->addStretch(1);
}

void GenerationPageWidget::updateFuelComboForRow(FuelInputControls& controls, int row)
{
    if (row < 0 || row >= static_cast<int>(controls.fuelFamilyCombos.size()) || row >= static_cast<int>(controls.fuelCombos.size()))
    {
        return;
    }

    QComboBox* familyCombo = controls.fuelFamilyCombos.at(static_cast<size_t>(row));
    QComboBox* fuelCombo = controls.fuelCombos.at(static_cast<size_t>(row));
    const QString family = familyCombo->currentText();
    fuelCombo->clear();
    for (int i = 0; i < static_cast<int>(ncfr::fuels().size()); ++i)
    {
        const ncfr::Fuel& fuel = ncfr::fuels().at(static_cast<size_t>(i));
        if (fromUtf8String(fuel.familyZh) == family)
        {
            fuelCombo->addItem(fromUtf8String(fuel.nameZh), i);
        }
    }
}

void GenerationPageWidget::updateMassFuelCombo(FuelInputControls& controls)
{
    if (controls.massFuelFamilyCombo == nullptr || controls.massFuelCombo == nullptr || controls.massFuelFamilyCombo2 == nullptr || controls.massFuelCombo2 == nullptr)
    {
        return;
    }

    const auto populate = [](QComboBox* familyCombo, QComboBox* fuelCombo) {
        const QString family = familyCombo->currentText();
        fuelCombo->clear();
        for (int i = 0; i < static_cast<int>(ncfr::fuels().size()); ++i)
        {
            const ncfr::Fuel& fuel = ncfr::fuels().at(static_cast<size_t>(i));
            if (fromUtf8String(fuel.familyZh) == family)
            {
                fuelCombo->addItem(fromUtf8String(fuel.nameZh), i);
            }
        }
    };
    populate(controls.massFuelFamilyCombo, controls.massFuelCombo);
    populate(controls.massFuelFamilyCombo2, controls.massFuelCombo2);
}

void GenerationPageWidget::updateNormalGenerationModeUi(FuelInputControls& controls)
{
    if (controls.normalModeRadio == nullptr || controls.massModeRadio == nullptr)
    {
        return;
    }

    const bool normalMode = controls.normalModeRadio->isChecked();
    controls.generationMode = normalMode ? NormalGenerationMode::Normal : NormalGenerationMode::MassProduction;
    if (controls.normalModePanel != nullptr)
    {
        controls.normalModePanel->setVisible(normalMode);
    }
    if (controls.massModePanel != nullptr)
    {
        controls.massModePanel->setVisible(!normalMode);
    }
    if (controls.generateButton != nullptr)
    {
        const bool controlsEnabled = controls.normalModeRadio->isEnabled();
        controls.generateButton->setEnabled(controlsEnabled);
        controls.generateButton->setToolTip(QString());
    }
}

void GenerationPageWidget::setGenerationButtonsEnabled(bool enabled)
{
    if (normalInput_.normalModeRadio != nullptr && normalInput_.massModeRadio != nullptr)
    {
        normalInput_.normalModeRadio->setEnabled(enabled);
        normalInput_.massModeRadio->setEnabled(enabled);
        updateNormalGenerationModeUi(normalInput_);
    }
    else if (normalInput_.generateButton != nullptr)
    {
        normalInput_.generateButton->setEnabled(enabled);
    }
    if (irradiatorInput_.generateButton != nullptr)
    {
        irradiatorInput_.generateButton->setEnabled(enabled);
    }
}

void GenerationPageWidget::submitGeneration(const FuelInputControls& controls)
{
    ncfr::BuildRequest request;
    try
    {
        request = buildRequestFromUi(controls);
    }
    catch (const std::exception& ex)
    {
        QMessageBox::warning(this, QString::fromUtf8("输入不完整"), QString::fromUtf8(ex.what()));
        return;
    }
    emit generationRequested(std::move(request));
}

ncfr::BuildRequest GenerationPageWidget::buildRequestFromUi(const FuelInputControls& controls) const
{
    ncfr::BuildRequest request;
    request.maximumSize = maximumSize_;
    request.selectedModeratorTypeIndices = checkedComboValues(controls.moderatorTypeCombo);
    request.selectedReflectorTypeIndices = checkedComboValues(controls.reflectorTypeCombo);
    if (request.selectedModeratorTypeIndices.empty())
    {
        throw std::runtime_error("请至少选择一个减速剂。");
    }
    if (request.selectedReflectorTypeIndices.empty())
    {
        throw std::runtime_error("请至少选择一个中子反射器。");
    }

    if (controls.generationMode == NormalGenerationMode::MassProduction)
    {
        if (controls.massFuelCombo == nullptr || controls.massFuelCombo->currentIndex() < 0 || controls.massFuelCombo2 == nullptr || controls.massFuelCombo2->currentIndex() < 0)
        {
            throw std::runtime_error("请选择量产模式使用的两种燃料。");
        }
        if (controls.massLengthSpin == nullptr || controls.massWidthSpin == nullptr || controls.massHeightSpin == nullptr)
        {
            throw std::runtime_error("量产模式布局控件未初始化。");
        }

        bool firstOk = false;
        bool secondOk = false;
        const int firstFuelIndex = controls.massFuelCombo->currentData().toInt(&firstOk);
        const int secondFuelIndex = controls.massFuelCombo2->currentData().toInt(&secondOk);
        if (!firstOk || !secondOk || firstFuelIndex < 0 || firstFuelIndex >= static_cast<int>(ncfr::fuels().size()) || secondFuelIndex < 0 || secondFuelIndex >= static_cast<int>(ncfr::fuels().size()))
        {
            throw std::runtime_error("请选择有效的量产燃料。");
        }
        const ncfr::Fuel& firstFuel = ncfr::fuels().at(static_cast<size_t>(firstFuelIndex));
        const ncfr::Fuel& secondFuel = ncfr::fuels().at(static_cast<size_t>(secondFuelIndex));
        if (firstFuel.selfPriming || secondFuel.selfPriming)
        {
            throw std::runtime_error("双燃料量产暂不支持自启动燃料（WIP）。");
        }

        const ncfr::MassProductionSpec mass{
            controls.massLengthSpin->value(),
            controls.massWidthSpin->value(),
            controls.massHeightSpin->value(),
        };
        int endpointFuelIndex = firstFuelIndex;
        int middleFuelIndex = secondFuelIndex;
        if (firstFuel.criticality < secondFuel.criticality)
        {
            endpointFuelIndex = firstFuelIndex;
            middleFuelIndex = secondFuelIndex;
        }
        else if (secondFuel.criticality < firstFuel.criticality)
        {
            endpointFuelIndex = secondFuelIndex;
            middleFuelIndex = firstFuelIndex;
        }
        else if (firstFuel.heat != secondFuel.heat)
        {
            endpointFuelIndex = firstFuel.heat < secondFuel.heat ? secondFuelIndex : firstFuelIndex;
            middleFuelIndex = firstFuel.heat < secondFuel.heat ? firstFuelIndex : secondFuelIndex;
        }
        else
        {
            endpointFuelIndex = std::max(firstFuelIndex, secondFuelIndex);
            middleFuelIndex = std::min(firstFuelIndex, secondFuelIndex);
        }
        request.fuelIndices = {endpointFuelIndex, middleFuelIndex};
        request.massProduction = mass;
        return request;
    }

    for (QComboBox* combo : controls.fuelCombos)
    {
        if (combo == nullptr || combo->currentIndex() < 0)
        {
            throw std::runtime_error("请选择每个燃料单元的燃料。");
        }
        request.fuelIndices.push_back(combo->currentData().toInt());
    }
    if (controls.fixedFuelCellCount == 5)
    {
        if (controls.irradiatorRecipeCombo == nullptr || controls.irradiatorRecipeCombo->currentIndex() < 0)
        {
            throw std::runtime_error("请选择辐照配方。");
        }
        bool ok = false;
        request.irradiatorRecipeIndex = controls.irradiatorRecipeCombo->currentData().toInt(&ok);
        if (!ok)
        {
            throw std::runtime_error("请选择有效的辐照配方。");
        }
    }
    return request;
}

void GenerationPageWidget::showLayer(int zeroBasedLayer)
{
    if (!currentResult_.has_value())
    {
        return;
    }
    gridWidget_->setLayer(zeroBasedLayer);
}

void GenerationPageWidget::showFuelReplacementCandidates(int x, int y, int z, int index)
{
    if (!currentResult_.has_value() || fuelReplacementPanel_ == nullptr || fuelReplacementTitle_ == nullptr || fuelReplacementList_ == nullptr)
    {
        return;
    }
    if (currentResult_->request.massProduction.has_value())
    {
        hideFuelReplacementPanel();
        emit statusMessageRequested(QString::fromUtf8("量产模式不支持单格燃料替换"));
        return;
    }

    const ncfr::Grid& grid = currentResult_->grid;
    if (!grid.inBounds(x, y, z) || index != grid.index(x, y, z))
    {
        hideFuelReplacementPanel();
        return;
    }

    const ncfr::Block& block = grid.at(x, y, z);
    if (block.kind != ncfr::BlockKind::FuelCell || block.type < 0 || block.type >= static_cast<int>(ncfr::fuels().size()))
    {
        hideFuelReplacementPanel();
        return;
    }

    selectedFuelCell_ = ncfr::Pos{x, y, z};
    const ncfr::Fuel& currentFuel = ncfr::fuels().at(static_cast<size_t>(block.type));
    fuelReplacementTitle_->setText(QString::fromUtf8("当前燃料：%1\n坐标：x=%2, y=%3, z=%4")
                                       .arg(fromUtf8String(currentFuel.nameZh))
                                       .arg(x)
                                       .arg(y)
                                       .arg(z));

    fuelReplacementList_->clear();
    for (int i = 0; i < static_cast<int>(ncfr::fuels().size()); ++i)
    {
        const ncfr::Fuel& fuel = ncfr::fuels().at(static_cast<size_t>(i));
        if (fuel.selfPriming != currentFuel.selfPriming)
        {
            continue;
        }

        QString text = fromUtf8String(fuel.nameZh);
        if (i == block.type)
        {
            text += QString::fromUtf8("（当前）");
        }
        auto* item = new QListWidgetItem(text, fuelReplacementList_);
        item->setData(Qt::UserRole, i);
        item->setToolTip(QString::fromUtf8("燃料：%1\n临界因子：%2\n基础产热：%3 H/t")
                             .arg(fromUtf8String(fuel.nameZh))
                             .arg(fuel.criticality)
                             .arg(fuel.heat));
        if (i == block.type)
        {
            fuelReplacementList_->setCurrentItem(item);
        }
    }

    fuelReplacementPanel_->show();
}

void GenerationPageWidget::replaceSelectedFuel(QListWidgetItem* item)
{
    if (item == nullptr || !currentResult_.has_value() || !selectedFuelCell_.has_value())
    {
        return;
    }
    if (currentResult_->request.massProduction.has_value())
    {
        hideFuelReplacementPanel();
        return;
    }

    bool ok = false;
    const int fuelIndex = item->data(Qt::UserRole).toInt(&ok);
    if (!ok || fuelIndex < 0 || fuelIndex >= static_cast<int>(ncfr::fuels().size()))
    {
        return;
    }

    const ncfr::Pos pos = *selectedFuelCell_;
    if (!currentResult_->grid.inBounds(pos.x, pos.y, pos.z))
    {
        hideFuelReplacementPanel();
        return;
    }

    ncfr::Grid trial = currentResult_->grid;
    ncfr::Block& target = trial.at(pos.x, pos.y, pos.z);
    if (target.kind != ncfr::BlockKind::FuelCell)
    {
        hideFuelReplacementPanel();
        return;
    }
    target.type = fuelIndex;

    std::vector<int> fuelIndices = ncfr::fuelIndicesInGrid(trial);
    if (!ncfr::rebuildFuelCellPorts(trial, fuelIndices))
    {
        QMessageBox::warning(this, QString::fromUtf8("警告"), replacementFailureMessage(QString::fromUtf8("外壳空间不足，无法为替换后的燃料集合重建输入/输出燃料单元端口。")));
        return;
    }

    ncfr::BuildRequest trialRequest = currentResult_->request;
    trialRequest.fuelIndices = fuelIndices;
    const ncfr::FuelSimulation sim = ncfr::simulateMixedFuel(trial);
    if (!ncfr::isFinalReactorValid(trial, trialRequest, sim))
    {
        QMessageBox::warning(this, QString::fromUtf8("警告"), replacementFailureMessage(simulationFailureReason(trialRequest, trial, sim)));
        return;
    }

    currentResult_->grid = std::move(trial);
    currentResult_->request = std::move(trialRequest);
    ncfr::updateResultMetrics(*currentResult_, sim);

    const int currentLayer = layerSpin_ != nullptr ? layerSpin_->value() - 1 : pos.y;
    gridWidget_->setGrid(&currentResult_->grid);
    gridWidget_->setLayer(currentLayer);
    showFuelReplacementCandidates(pos.x, pos.y, pos.z, currentResult_->grid.index(pos.x, pos.y, pos.z));
    exportJsonButton_->setEnabled(true);
    emit statusMessageRequested(QString::fromUtf8("燃料已替换"));
}

void GenerationPageWidget::hideFuelReplacementPanel()
{
    selectedFuelCell_.reset();
    if (fuelReplacementList_ != nullptr)
    {
        fuelReplacementList_->clear();
    }
    if (fuelReplacementTitle_ != nullptr)
    {
        fuelReplacementTitle_->clear();
    }
    if (fuelReplacementPanel_ != nullptr)
    {
        fuelReplacementPanel_->hide();
    }
}

void GenerationPageWidget::updateResultView()
{
    if (!currentResult_.has_value())
    {
        clearResult();
        return;
    }

    hideFuelReplacementPanel();

    const ncfr::OptimizationResult& result = *currentResult_;
    layerSpin_->blockSignals(true);
    layerSpin_->setRange(1, result.grid.height());
    layerSpin_->setValue(1);
    layerSpin_->setEnabled(true);
    layerSpin_->blockSignals(false);

    gridWidget_->setGrid(&result.grid);
    gridWidget_->setLayer(0);
}
