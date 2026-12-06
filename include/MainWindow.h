#pragma once

#include "Optimizer.h"

#include <QMainWindow>

#include <atomic>
#include <memory>

class QCloseEvent;
class GenerationPageWidget;
class GenerationProgressDialog;
class HomePageWidget;
class QStackedWidget;
class QThread;
class SimulationPageWidget;

class MainWindow : public QMainWindow
{
public:
    explicit MainWindow(QWidget* parent = nullptr);

private:
    void closeEvent(QCloseEvent* event) override;

    void openGenerationPage();
    void openSimulationPage();
    void showHomePage();
    void startGeneration(ncfr::BuildRequest request);
    void showGenerationDialog();
    void closeGenerationDialog();
    void requestCancelGeneration();
    void finishGenerationSuccess(ncfr::OptimizationResult result);
    void finishGenerationFailure(const QString& message);
    void finishGenerationCanceled();
    void exportResultAsJson();

    QStackedWidget* pageStack_ = nullptr;
    HomePageWidget* homePage_ = nullptr;
    GenerationPageWidget* generationPage_ = nullptr;
    SimulationPageWidget* simulationPage_ = nullptr;
    GenerationProgressDialog* generationDialog_ = nullptr;
    QThread* generationThread_ = nullptr;
    std::shared_ptr<std::atomic_bool> generationCancelFlag_;
};
