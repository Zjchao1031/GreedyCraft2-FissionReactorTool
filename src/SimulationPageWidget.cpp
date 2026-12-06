#include "SimulationPageWidget.h"

#include "Data.h"
#include "NumericSpinBox.h"
#include "ReactorJsonExport.h"
#include "ReactorValidation.h"
#include "ReactorGridWidget.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QColor>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMessageBox>
#include <QPair>
#include <QPushButton>
#include <QSpinBox>
#include <QStringList>
#include <QVBoxLayout>

#include <algorithm>
#include <cstdlib>
#include <string>
#include <utility>

namespace
{

QString fromUtf8String(const std::string& text)
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

QString validationIssueText(const ncfr::ReactorValidationIssue& issue, int number)
{
    QString text = QString::fromUtf8("%1. %2").arg(number).arg(fromUtf8String(issue.message));
    if (issue.positions.empty())
    {
        return text;
    }

    constexpr size_t kPositionLimit = 5;
    const size_t shown = std::min(issue.positions.size(), kPositionLimit);
    QStringList coordinates;
    coordinates.reserve(static_cast<qsizetype>(shown));
    for (size_t index = 0; index < shown; ++index)
    {
        const ncfr::Pos& position = issue.positions.at(index);
        coordinates.push_back(QString::fromUtf8("(x=%1, y=%2, z=%3)")
                                  .arg(position.x)
                                  .arg(position.y)
                                  .arg(position.z));
    }

    text += QString::fromUtf8("\n   位置：%1").arg(coordinates.join(QString::fromUtf8("、")));
    if (issue.positions.size() > shown)
    {
        text += QString::fromUtf8(" 等 %1 处").arg(static_cast<qulonglong>(issue.positions.size()));
    }
    return text;
}

QString validationWarningPositionsText(const ncfr::ReactorValidationIssue& issue)
{
    constexpr size_t kPositionLimit = 32;
    const size_t shown = std::min(issue.positions.size(), kPositionLimit);
    QStringList coordinates;
    coordinates.reserve(static_cast<qsizetype>(shown));
    for (size_t index = 0; index < shown; ++index)
    {
        const ncfr::Pos& position = issue.positions.at(index);
        coordinates.push_back(QString::fromUtf8("(x=%1, y=%2, z=%3)").arg(position.x).arg(position.y).arg(position.z));
    }
    if (shown < issue.positions.size())
    {
        coordinates.push_back(QString::fromUtf8("……另有 %1 处").arg(static_cast<qulonglong>(issue.positions.size() - shown)));
    }
    return coordinates.join(QString::fromUtf8("\n"));
}

QSpinBox* createDimensionSpinBox(QWidget* parent, int maximum)
{
    auto* spinBox = new NumericSpinBox(parent);
    spinBox->setRange(ncfr::kMinReactorFrameSize, maximum);
    spinBox->setValue(ncfr::kMinReactorFrameSize);
    spinBox->setMinimumWidth(72);
    spinBox->setAlignment(Qt::AlignCenter);
    return spinBox;
}

ncfr::Grid makeCasingFrame(int a, int b, int c)
{
    ncfr::Grid grid(a, b, c);
    for (int z = 0; z < grid.depth(); ++z)
    {
        for (int y = 0; y < grid.height(); ++y)
        {
            for (int x = 0; x < grid.width(); ++x)
            {
                if (grid.isBoundary(x, y, z))
                {
                    grid.at(x, y, z) = {ncfr::BlockKind::Casing, -1};
                }
            }
        }
    }
    return grid;
}

QString nextValidationResultFilePath(const QString& directoryPath)
{
    const QDir directory(directoryPath);
    for (int index = 0; ; ++index)
    {
        const QString path = directory.filePath(QString::fromUtf8("Validation Result %1.json").arg(index));
        if (!QFileInfo::exists(path))
        {
            return path;
        }
    }
}

template <typename Visitor>
void forEachCellOnLine(int fromX, int fromZ, int toX, int toZ, Visitor&& visitor)
{
    int x = fromX;
    int z = fromZ;
    const int deltaX = std::abs(toX - fromX);
    const int deltaZ = std::abs(toZ - fromZ);
    const int stepX = fromX < toX ? 1 : -1;
    const int stepZ = fromZ < toZ ? 1 : -1;
    int error = deltaX - deltaZ;

    while (true)
    {
        visitor(x, z);
        if (x == toX && z == toZ)
        {
            break;
        }

        const int doubledError = 2 * error;
        if (doubledError > -deltaZ)
        {
            error -= deltaZ;
            x += stepX;
        }
        if (doubledError < deltaX)
        {
            error += deltaX;
            z += stepZ;
        }
    }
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

QWidget* createLegendPanel(QWidget* parent)
{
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

    auto* group = new QGroupBox(QString::fromUtf8("图例"), parent);
    auto* layout = new QHBoxLayout(group);
    layout->setSpacing(12);
    for (const auto& entry : entries)
    {
        layout->addWidget(createLegendItem(entry.first, ReactorGridWidget::colorForKind(entry.second), group));
    }
    layout->addStretch(1);
    return group;
}

} // namespace

SimulationPageWidget::BlockChoice SimulationPageWidget::makeBlockChoice(ncfr::Block block, bool boundaryOnly)
{
    return {
        fromUtf8String(ncfr::blockDisplayName(block)),
        block,
        boundaryOnly,
    };
}

std::vector<SimulationPageWidget::BlockCategory> SimulationPageWidget::buildBlockCatalog()
{
    std::vector<BlockCategory> categories;
    categories.reserve(8);

    BlockCategory fuelCells{QString::fromUtf8("燃料单元"), {}};
    for (int index = 0; index < static_cast<int>(ncfr::fuels().size()); ++index)
    {
        fuelCells.choices.push_back(makeBlockChoice({ncfr::BlockKind::FuelCell, index}));
    }
    categories.push_back(std::move(fuelCells));

    BlockCategory sinks{QString::fromUtf8("散热器"), {}};
    for (int index = 0; index < static_cast<int>(ncfr::sinkTypes().size()); ++index)
    {
        sinks.choices.push_back(makeBlockChoice({ncfr::BlockKind::Sink, index}));
    }
    categories.push_back(std::move(sinks));

    BlockCategory moderators{QString::fromUtf8("减速剂"), {}};
    for (int index = 0; index < static_cast<int>(ncfr::moderatorTypes().size()); ++index)
    {
        moderators.choices.push_back(makeBlockChoice({ncfr::BlockKind::Moderator, index}));
    }
    categories.push_back(std::move(moderators));

    BlockCategory reflectors{QString::fromUtf8("反射器"), {}};
    for (int index = 0; index < static_cast<int>(ncfr::reflectorTypes().size()); ++index)
    {
        reflectors.choices.push_back(makeBlockChoice({ncfr::BlockKind::Reflector, index}));
    }
    categories.push_back(std::move(reflectors));

    BlockCategory shields{QString::fromUtf8("中子防护屏"), {}};
    for (int index = 0; index < static_cast<int>(ncfr::shieldTypes().size()); ++index)
    {
        shields.choices.push_back(makeBlockChoice({ncfr::BlockKind::Shield, index}));
    }
    categories.push_back(std::move(shields));

    BlockCategory irradiators{QString::fromUtf8("辐照器"), {}};
    for (int index = 0; index < static_cast<int>(ncfr::irradiatorRecipeTypes().size()); ++index)
    {
        irradiators.choices.push_back(makeBlockChoice({ncfr::BlockKind::Irradiator, index}));
    }
    categories.push_back(std::move(irradiators));

    categories.push_back({
        QString::fromUtf8("导体"),
        {makeBlockChoice({ncfr::BlockKind::Conductor, -1})},
    });
    BlockCategory shell{QString::fromUtf8("外壳"), {}};
    shell.choices = {
        makeBlockChoice({ncfr::BlockKind::Casing, -1}, true),
        makeBlockChoice({ncfr::BlockKind::VentIn, -1}, true),
        makeBlockChoice({ncfr::BlockKind::VentOut, -1}, true),
        makeBlockChoice({ncfr::BlockKind::Controller, -1}, true),
        makeBlockChoice({ncfr::BlockKind::Source, -1}, true),
        makeBlockChoice({ncfr::BlockKind::CellPort, ncfr::genericFuelCellPortType(ncfr::FuelCellPortRole::Input)}, true),
        makeBlockChoice({ncfr::BlockKind::CellPort, ncfr::genericFuelCellPortType(ncfr::FuelCellPortRole::Output)}, true),
        makeBlockChoice({ncfr::BlockKind::IrradiatorPort, ncfr::irradiatorPortType(ncfr::FuelCellPortRole::Input)}, true),
        makeBlockChoice({ncfr::BlockKind::IrradiatorPort, ncfr::irradiatorPortType(ncfr::FuelCellPortRole::Output)}, true),
    };
    categories.push_back(std::move(shell));

    return categories;
}

SimulationPageWidget::SimulationPageWidget(ncfr::ReactorSizeLimits maximumSize, QWidget* parent)
    : QWidget(parent),
      maximumSize_(maximumSize),
      selectedBlock_{ncfr::BlockKind::Empty, -1}
{
    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(12, 12, 12, 12);
    rootLayout->setSpacing(10);

    auto* headerLayout = new QHBoxLayout();
    backButton_ = new QPushButton(QString::fromUtf8("返回首页"), this);
    backButton_->setMinimumWidth(110);
    headerLayout->addWidget(backButton_);

    auto* titleLabel = new QLabel(QString::fromUtf8("裂变反应堆模拟"), this);
    titleLabel->setStyleSheet(QStringLiteral("font-size: 18px; font-weight: 600;"));
    headerLayout->addWidget(titleLabel);
    headerLayout->addStretch(1);
    rootLayout->addLayout(headerLayout);

    rootLayout->addWidget(createFrameControls());

    auto* reactorLayout = new QHBoxLayout();
    reactorLayout->setSpacing(10);
    reactorLayout->addWidget(createReactorPanel(), 1);
    reactorLayout->addWidget(createBlockBrowser());
    rootLayout->addLayout(reactorLayout, 1);

    connect(backButton_, &QPushButton::clicked, this, &SimulationPageWidget::backRequested);
    connect(lengthXSpinBox_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this]() {
        resetToDefaultFrame();
    });
    connect(heightYSpinBox_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this]() {
        resetToDefaultFrame();
    });
    connect(widthZSpinBox_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this]() {
        resetToDefaultFrame();
    });
    connect(layerSpinBox_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int layer) {
        gridWidget_->setLayer(layer - 1);
    });
    connect(clearLayoutButton_, &QPushButton::clicked, this, [this]() {
        const QMessageBox::StandardButton answer = QMessageBox::question(
            this,
            QString::fromUtf8("清空布局"),
            QString::fromUtf8("是否清空当前布局并恢复默认框架？"),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (answer == QMessageBox::Yes)
        {
            resetToDefaultFrame();
        }
    });
    connect(startValidationButton_, &QPushButton::clicked, this, &SimulationPageWidget::validateReactor);
    connect(categoryComboBox_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() {
        clearBlockSearch();
    });
    connect(blockSearchLineEdit_, &QLineEdit::textChanged, this, [this]() {
        populateBlockList();
    });
    connect(blockList_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* current, QListWidgetItem*) {
        refreshSelectedBlock(current);
    });
    connect(gridWidget_, &ReactorGridWidget::cellDragSegment, this, &SimulationPageWidget::paintDragSegment);
    connect(gridWidget_, &ReactorGridWidget::cellResetSegment, this, &SimulationPageWidget::resetDragSegment);

    populateCategoryCombo();
    populateBlockList();
    resetToDefaultFrame();
}

SimulationPageWidget::~SimulationPageWidget()
{
    if (gridWidget_ != nullptr)
    {
        gridWidget_->setGrid(nullptr);
    }
}

QWidget* SimulationPageWidget::createFrameControls()
{
    auto* group = new QGroupBox(QString::fromUtf8("反应堆框架尺寸"), this);
    auto* layout = new QHBoxLayout(group);
    layout->setSpacing(8);

    layout->addWidget(new QLabel(QString::fromUtf8("长（x）"), group));
    lengthXSpinBox_ = createDimensionSpinBox(group, maximumSize_.lengthX);
    layout->addWidget(lengthXSpinBox_);
    layout->addSpacing(12);

    layout->addWidget(new QLabel(QString::fromUtf8("高（y）"), group));
    heightYSpinBox_ = createDimensionSpinBox(group, maximumSize_.heightY);
    layout->addWidget(heightYSpinBox_);
    layout->addSpacing(12);

    layout->addWidget(new QLabel(QString::fromUtf8("宽（z）"), group));
    widthZSpinBox_ = createDimensionSpinBox(group, maximumSize_.widthZ);
    layout->addWidget(widthZSpinBox_);
    layout->addSpacing(16);

    clearLayoutButton_ = new QPushButton(QString::fromUtf8("清空布局"), group);
    clearLayoutButton_->setFixedSize(110, 34);
    layout->addWidget(clearLayoutButton_);

    startValidationButton_ = new QPushButton(QString::fromUtf8("开始验证"), group);
    startValidationButton_->setFixedSize(110, 34);
    layout->addWidget(startValidationButton_);
    layout->addStretch(1);
    return group;
}

QWidget* SimulationPageWidget::createReactorPanel()
{
    auto* group = new QGroupBox(QString::fromUtf8("二维分层框架"), this);
    auto* layout = new QVBoxLayout(group);
    layout->setSpacing(8);

    auto* layerLayout = new QHBoxLayout();
    layerLayout->addWidget(new QLabel(QString::fromUtf8("层"), group));
    layerSpinBox_ = new NumericSpinBox(group);
    layerSpinBox_->setRange(1, 1);
    layerSpinBox_->setValue(1);
    layerSpinBox_->setMinimumWidth(80);
    layerSpinBox_->setAlignment(Qt::AlignCenter);
    layerLayout->addWidget(layerSpinBox_);
    layerLayout->addStretch(1);
    layout->addLayout(layerLayout);

    gridWidget_ = new ReactorGridWidget(group);
    layout->addWidget(gridWidget_, 1);
    layout->addWidget(createLegendPanel(group));
    return group;
}

QWidget* SimulationPageWidget::createBlockBrowser()
{
    auto* group = new QGroupBox(QString::fromUtf8("方块栏"), this);
    group->setMinimumWidth(330);
    auto* layout = new QVBoxLayout(group);
    layout->setContentsMargins(10, 12, 10, 10);
    layout->setSpacing(8);

    auto* categoryLayout = new QHBoxLayout();
    categoryLayout->addWidget(new QLabel(QString::fromUtf8("类别"), group));
    categoryComboBox_ = new QComboBox(group);
    categoryLayout->addWidget(categoryComboBox_, 1);
    layout->addLayout(categoryLayout);

    blockSearchLineEdit_ = new QLineEdit(group);
    blockSearchLineEdit_->setClearButtonEnabled(true);
    blockSearchLineEdit_->setPlaceholderText(QString::fromUtf8("输入名称关键字，模糊搜索"));
    layout->addWidget(blockSearchLineEdit_);

    blockList_ = new QListWidget(group);
    blockList_->setSelectionMode(QAbstractItemView::SingleSelection);
    blockList_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    blockList_->setWordWrap(true);
    layout->addWidget(blockList_, 1);

    auto* summaryGroup = new QGroupBox(QString::fromUtf8("当前选择"), group);
    auto* summaryLayout = new QVBoxLayout(summaryGroup);
    summaryLayout->setSpacing(4);
    categorySummaryLabel_ = new QLabel(QString::fromUtf8("类别：未选择"), summaryGroup);
    nameSummaryLabel_ = new QLabel(QString::fromUtf8("名称：未选择"), summaryGroup);
    nameSummaryLabel_->setWordWrap(true);
    summaryLayout->addWidget(categorySummaryLabel_);
    summaryLayout->addWidget(nameSummaryLabel_);
    layout->addWidget(summaryGroup);
    return group;
}

void SimulationPageWidget::populateCategoryCombo()
{
    blockCatalog_ = buildBlockCatalog();
    categoryComboBox_->clear();
    for (int index = 0; index < static_cast<int>(blockCatalog_.size()); ++index)
    {
        categoryComboBox_->addItem(blockCatalog_.at(static_cast<size_t>(index)).name, index);
    }
    if (categoryComboBox_->count() > 0)
    {
        categoryComboBox_->setCurrentIndex(0);
    }
}

void SimulationPageWidget::populateBlockList()
{
    blockList_->blockSignals(true);
    blockList_->clear();

    const int categoryIndex = categoryComboBox_->currentData().toInt();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(blockCatalog_.size()))
    {
        blockList_->blockSignals(false);
        refreshSelectedBlock(nullptr);
        return;
    }

    const QString query = blockSearchLineEdit_->text().trimmed();
    QListWidgetItem* firstMatch = nullptr;
    const BlockCategory& category = blockCatalog_.at(static_cast<size_t>(categoryIndex));
    for (const BlockChoice& choice : category.choices)
    {
        if (!query.isEmpty() && !choice.name.contains(query, Qt::CaseInsensitive))
        {
            continue;
        }

        auto* item = new QListWidgetItem(choice.name, blockList_);
        item->setData(Qt::UserRole, static_cast<int>(choice.block.kind));
        item->setData(Qt::UserRole + 1, choice.block.type);
        item->setData(Qt::UserRole + 2, choice.boundaryOnly);
        if (firstMatch == nullptr)
        {
            firstMatch = item;
        }
    }

    if (firstMatch != nullptr)
    {
        blockList_->setCurrentItem(firstMatch);
    }
    blockList_->blockSignals(false);
    refreshSelectedBlock(firstMatch);
}

void SimulationPageWidget::refreshSelectedBlock(QListWidgetItem* item)
{
    const QString categoryName = categoryComboBox_->currentText();
    categorySummaryLabel_->setText(QString::fromUtf8("类别：%1").arg(categoryName.isEmpty() ? QString::fromUtf8("未选择") : categoryName));
    if (item == nullptr)
    {
        selectedBlock_ = {ncfr::BlockKind::Empty, -1};
        selectedBoundaryOnly_ = false;
        nameSummaryLabel_->setText(QString::fromUtf8("名称：未选择"));
        return;
    }

    bool kindOk = false;
    bool typeOk = false;
    const int kindValue = item->data(Qt::UserRole).toInt(&kindOk);
    const int typeValue = item->data(Qt::UserRole + 1).toInt(&typeOk);
    if (!kindOk || !typeOk || kindValue < 0 || kindValue > static_cast<int>(ncfr::BlockKind::Sink))
    {
        selectedBlock_ = {ncfr::BlockKind::Empty, -1};
        selectedBoundaryOnly_ = false;
        nameSummaryLabel_->setText(QString::fromUtf8("名称：未选择"));
        return;
    }

    selectedBlock_ = {static_cast<ncfr::BlockKind>(kindValue), typeValue};
    selectedBoundaryOnly_ = item->data(Qt::UserRole + 2).toBool();
    nameSummaryLabel_->setText(QString::fromUtf8("名称：%1").arg(item->text()));
}

void SimulationPageWidget::clearBlockSearch()
{
    blockSearchLineEdit_->blockSignals(true);
    blockSearchLineEdit_->clear();
    blockSearchLineEdit_->blockSignals(false);
    populateBlockList();
}

void SimulationPageWidget::paintDragSegment(int fromX, int fromZ, int toX, int toZ, int layer)
{
    if (!grid_.has_value() || selectedBlock_.kind == ncfr::BlockKind::Empty ||
        layer < 0 || layer >= grid_->height())
    {
        return;
    }

    bool changed = false;
    forEachCellOnLine(fromX, fromZ, toX, toZ, [&](int x, int z) {
        if (grid_->inBounds(x, layer, z) && canPlaceSelectedAt(x, layer, z))
        {
            ncfr::Block& target = grid_->at(x, layer, z);
            if (target.kind != selectedBlock_.kind || target.type != selectedBlock_.type)
            {
                target = selectedBlock_;
                changed = true;
            }
        }
    });

    if (changed)
    {
        gridWidget_->refreshGrid();
    }
}

void SimulationPageWidget::resetDragSegment(int fromX, int fromZ, int toX, int toZ, int layer)
{
    if (!grid_.has_value() || layer < 0 || layer >= grid_->height())
    {
        return;
    }

    bool changed = false;
    forEachCellOnLine(fromX, fromZ, toX, toZ, [&](int x, int z) {
        if (!grid_->inBounds(x, layer, z))
        {
            return;
        }

        const ncfr::Block resetBlock = grid_->isBoundary(x, layer, z)
            ? ncfr::Block{ncfr::BlockKind::Casing, -1}
            : ncfr::Block{ncfr::BlockKind::Empty, -1};
        ncfr::Block& target = grid_->at(x, layer, z);
        if (target.kind != resetBlock.kind || target.type != resetBlock.type)
        {
            target = resetBlock;
            changed = true;
        }
    });

    if (changed)
    {
        gridWidget_->refreshGrid();
    }
}

bool SimulationPageWidget::canPlaceSelectedAt(int x, int y, int z) const noexcept
{
    if (!grid_.has_value() || !grid_->inBounds(x, y, z))
    {
        return false;
    }

    const bool boundary = grid_->isBoundary(x, y, z);
    return selectedBoundaryOnly_ ? boundary : !boundary;
}

void SimulationPageWidget::resetToDefaultFrame()
{
    const ncfr::ReactorSizeLimits frameSize{
        lengthXSpinBox_->value(),
        widthZSpinBox_->value(),
        heightYSpinBox_->value(),
    };

    gridWidget_->setGrid(nullptr);
    grid_ = makeCasingFrame(frameSize.interiorA(), frameSize.interiorB(), frameSize.interiorC());
    gridWidget_->setGrid(&*grid_);
    updateLayerRange();
}

void SimulationPageWidget::updateLayerRange()
{
    const int layerCount = grid_.has_value() ? grid_->height() : 1;
    layerSpinBox_->blockSignals(true);
    layerSpinBox_->setRange(1, layerCount);
    layerSpinBox_->setValue(1);
    layerSpinBox_->blockSignals(false);
    if (grid_.has_value())
    {
        gridWidget_->setLayer(0);
    }
}

void SimulationPageWidget::validateReactor()
{
    if (!grid_.has_value())
    {
        QMessageBox::warning(this, QString::fromUtf8("无法正常运行"), QString::fromUtf8("反应堆布局未初始化，无法执行验证。"));
        return;
    }

    startValidationButton_->setEnabled(false);
    startValidationButton_->setText(QString::fromUtf8("验证中..."));
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const ncfr::ReactorValidationReport report = ncfr::validateReactorForOperation(*grid_);
    QApplication::restoreOverrideCursor();
    startValidationButton_->setText(QString::fromUtf8("开始验证"));
    startValidationButton_->setEnabled(true);

    showValidationResult(*grid_, report);
}

void SimulationPageWidget::showValidationResult(const ncfr::Grid& grid, const ncfr::ReactorValidationReport& report)
{
    QMessageBox messageBox(this);
    const bool hasWarnings = report.warningCount() > 0;
    const QString passTitle = hasWarnings ? QString::fromUtf8("验证通过（存在警告）") : QString::fromUtf8("验证通过");
    messageBox.setWindowTitle(report.operable ? passTitle : QString::fromUtf8("无法正常运行"));
    messageBox.setIcon(report.operable ? QMessageBox::Information : QMessageBox::Warning);

    if (report.operable)
    {
        QString text = QString::fromUtf8("反应堆可正常运行。");
        if (hasWarnings)
        {
            QStringList warningSections;
            for (const ncfr::ReactorValidationIssue& issue : report.issues)
            {
                if (issue.severity != ncfr::ReactorValidationSeverity::Warning)
                {
                    continue;
                }
                if (!issue.positions.empty())
                {
                    warningSections.push_back(QString::fromUtf8("以下散热器不满足摆放规则，但不影响反应堆安全运行：\n%1").arg(validationWarningPositionsText(issue)));
                }
                else
                {
                    warningSections.push_back(fromUtf8String(issue.message));
                }
            }
            text += QString::fromUtf8("\n\n%1").arg(warningSections.join(QString::fromUtf8("\n\n")));
        }
        messageBox.setText(text);
    }
    else
    {
        QStringList reasons;
        reasons.reserve(static_cast<qsizetype>(report.errorCount()));
        for (const ncfr::ReactorValidationIssue& issue : report.issues)
        {
            if (issue.severity == ncfr::ReactorValidationSeverity::Error)
            {
                reasons.push_back(validationIssueText(issue, static_cast<int>(reasons.size()) + 1));
            }
        }
        if (reasons.isEmpty())
        {
            reasons.push_back(QString::fromUtf8("未获得可用的验证结果。"));
        }
        messageBox.setText(QString::fromUtf8("反应堆无法正常运行。原因：\n\n%1").arg(reasons.join(QString::fromUtf8("\n"))));
    }

    QPushButton* exportButton = messageBox.addButton(QString::fromUtf8("将结果导出为JSON格式"), QMessageBox::ActionRole);
    QPushButton* closeButton = messageBox.addButton(QString::fromUtf8("关闭"), QMessageBox::RejectRole);
    messageBox.setDefaultButton(closeButton);
    messageBox.setEscapeButton(closeButton);
    messageBox.exec();
    if (messageBox.clickedButton() == exportButton)
    {
        exportValidationResultAsJson(grid, report);
    }
}

void SimulationPageWidget::exportValidationResultAsJson(const ncfr::Grid& grid, const ncfr::ReactorValidationReport& report)
{
    const QString exportDirectory = QCoreApplication::applicationDirPath();
    if (exportDirectory.isEmpty())
    {
        QMessageBox::critical(this, QString::fromUtf8("导出失败"), QString::fromUtf8("未找到程序所在目录。"));
        return;
    }

    const QString filePath = nextValidationResultFilePath(exportDirectory);
    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly | QIODevice::Text))
    {
        QMessageBox::critical(this, QString::fromUtf8("导出失败"), QString::fromUtf8("无法创建文件：%1").arg(filePath));
        return;
    }

    const QByteArray json = ncfr::validationResultToJsonDocument(grid, report).toJson(QJsonDocument::Indented);
    if (file.write(json) != json.size())
    {
        file.close();
        QFile::remove(filePath);
        QMessageBox::critical(this, QString::fromUtf8("导出失败"), QString::fromUtf8("写入文件失败：%1").arg(filePath));
        return;
    }

    file.close();
    QMessageBox::information(this, QString::fromUtf8("导出完成"), QString::fromUtf8("已导出到：\n%1").arg(filePath));
}
