#pragma once

#include "Grid.h"
#include "Optimizer.h"
#include "ReactorValidation.h"

#include <QString>
#include <QWidget>

#include <optional>
#include <vector>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QSpinBox;
class ReactorGridWidget;

class SimulationPageWidget final : public QWidget
{
    Q_OBJECT

public:
    explicit SimulationPageWidget(ncfr::ReactorSizeLimits maximumSize, QWidget* parent = nullptr);
    ~SimulationPageWidget() override;

signals:
    void backRequested();

private:
    struct BlockChoice
    {
        QString name;
        ncfr::Block block;
        bool boundaryOnly = false;
    };

    struct BlockCategory
    {
        QString name;
        std::vector<BlockChoice> choices;
    };

    QWidget* createFrameControls();
    QWidget* createReactorPanel();
    QWidget* createBlockBrowser();
    static BlockChoice makeBlockChoice(ncfr::Block block, bool boundaryOnly = false);
    static std::vector<BlockCategory> buildBlockCatalog();
    void populateCategoryCombo();
    void populateBlockList();
    void refreshSelectedBlock(QListWidgetItem* item);
    void clearBlockSearch();
    void paintDragSegment(int fromX, int fromZ, int toX, int toZ, int layer);
    void resetDragSegment(int fromX, int fromZ, int toX, int toZ, int layer);
    bool canPlaceSelectedAt(int x, int y, int z) const noexcept;
    void resetToDefaultFrame();
    void updateLayerRange();
    void validateReactor();
    void showValidationResult(const ncfr::Grid& grid, const ncfr::ReactorValidationReport& report);
    void exportValidationResultAsJson(const ncfr::Grid& grid, const ncfr::ReactorValidationReport& report);

    ncfr::ReactorSizeLimits maximumSize_;
    std::optional<ncfr::Grid> grid_;
    std::vector<BlockCategory> blockCatalog_;
    ncfr::Block selectedBlock_;
    bool selectedBoundaryOnly_ = false;

    QPushButton* backButton_ = nullptr;
    QSpinBox* lengthXSpinBox_ = nullptr;
    QSpinBox* heightYSpinBox_ = nullptr;
    QSpinBox* widthZSpinBox_ = nullptr;
    QPushButton* clearLayoutButton_ = nullptr;
    QPushButton* startValidationButton_ = nullptr;
    QSpinBox* layerSpinBox_ = nullptr;
    ReactorGridWidget* gridWidget_ = nullptr;
    QComboBox* categoryComboBox_ = nullptr;
    QLineEdit* blockSearchLineEdit_ = nullptr;
    QListWidget* blockList_ = nullptr;
    QLabel* categorySummaryLabel_ = nullptr;
    QLabel* nameSummaryLabel_ = nullptr;
};
