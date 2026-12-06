#pragma once

#include "Optimizer.h"

#include <QWidget>

#include <optional>
#include <vector>

class QComboBox;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QRadioButton;
class QString;
class QSpinBox;
class QVBoxLayout;
class ReactorGridWidget;

class GenerationPageWidget final : public QWidget
{
    Q_OBJECT

public:
    explicit GenerationPageWidget(ncfr::ReactorSizeLimits maximumSize, QWidget* parent = nullptr);
    ~GenerationPageWidget() override;

    const ncfr::OptimizationResult* currentResult() const noexcept;
    void showResult(ncfr::OptimizationResult result);
    void clearResult();
    void setGenerationBusy(bool busy);

signals:
    void backRequested();
    void generationRequested(ncfr::BuildRequest request);
    void exportRequested();
    void statusMessageRequested(const QString& message);

private:
    enum class NormalGenerationMode
    {
        Normal,
        MassProduction,
    };

    struct FuelInputControls
    {
        NormalGenerationMode generationMode = NormalGenerationMode::Normal;
        QRadioButton* normalModeRadio = nullptr;
        QRadioButton* massModeRadio = nullptr;
        QWidget* normalModePanel = nullptr;
        QWidget* massModePanel = nullptr;
        QComboBox* fuelCellCountCombo = nullptr;
        QVBoxLayout* fuelRowsLayout = nullptr;
        std::vector<QComboBox*> fuelFamilyCombos;
        std::vector<QComboBox*> fuelCombos;
        QComboBox* massFuelFamilyCombo = nullptr;
        QComboBox* massFuelCombo = nullptr;
        QComboBox* massFuelFamilyCombo2 = nullptr;
        QComboBox* massFuelCombo2 = nullptr;
        QSpinBox* massLengthSpin = nullptr;
        QSpinBox* massWidthSpin = nullptr;
        QSpinBox* massHeightSpin = nullptr;
        QComboBox* irradiatorRecipeCombo = nullptr;
        QComboBox* moderatorTypeCombo = nullptr;
        QComboBox* reflectorTypeCombo = nullptr;
        QPushButton* generateButton = nullptr;
        int fixedFuelCellCount = 0;
    };

    QWidget* createInputPanel();
    QWidget* createGridPanel();
    QWidget* createLegendPanel();
    QWidget* createFuelReplacementPanel();
    QWidget* createFuelInputPanel(const QString& title, FuelInputControls& controls, QWidget* parent, const std::vector<int>& selectableFuelCounts, int fixedFuelCellCount, bool supportsGenerationModes = false);
    void submitGeneration(const FuelInputControls& controls);
    ncfr::BuildRequest buildRequestFromUi(const FuelInputControls& controls) const;
    void rebuildFuelRows(FuelInputControls& controls);
    void updateFuelComboForRow(FuelInputControls& controls, int row);
    void updateMassFuelCombo(FuelInputControls& controls);
    void updateNormalGenerationModeUi(FuelInputControls& controls);
    void setGenerationButtonsEnabled(bool enabled);
    void showLayer(int zeroBasedLayer);
    void updateResultView();
    void showFuelReplacementCandidates(int x, int y, int z, int index);
    void replaceSelectedFuel(QListWidgetItem* item);
    void hideFuelReplacementPanel();

    FuelInputControls normalInput_;
    FuelInputControls irradiatorInput_;
    QPushButton* backButton_ = nullptr;
    QPushButton* exportJsonButton_ = nullptr;
    QSpinBox* layerSpin_ = nullptr;
    ReactorGridWidget* gridWidget_ = nullptr;
    QWidget* fuelReplacementPanel_ = nullptr;
    QLabel* fuelReplacementTitle_ = nullptr;
    QListWidget* fuelReplacementList_ = nullptr;
    ncfr::ReactorSizeLimits maximumSize_;

    std::optional<ncfr::OptimizationResult> currentResult_;
    std::optional<ncfr::Pos> selectedFuelCell_;
};
