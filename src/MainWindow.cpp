#include "MainWindow.h"

#include "Data.h"
#include "FuelSpecialCases.h"
#include "GenerationPageWidget.h"
#include "GenerationProgressDialog.h"
#include "HomePageWidget.h"
#include "ReactorJsonExport.h"
#include "SimulationPageWidget.h"
#include "Simulator.h"

#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QMetaObject>
#include <QStackedWidget>
#include <QStatusBar>
#include <QThread>

#include <exception>
#include <map>
#include <set>
#include <string>
#include <utility>

namespace {

QString fromUtf8String(const std::string& text)
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

QString exceptionMessageOrFallback(const std::exception& exception, const QString& fallback)
{
    const QString message = QString::fromUtf8(exception.what()).trimmed();
    return message.isEmpty() ? fallback : message;
}

using ncfr::blockKindKey;
using ncfr::fuelToJson;
using ncfr::gridToJson;

QJsonObject sizeToJson(const ncfr::Grid& grid)
{
    return {
        {QStringLiteral("x"), grid.internalA()},
        {QStringLiteral("y"), grid.internalB()},
        {QStringLiteral("z"), grid.internalC()},
    };
}

QJsonObject fullSizeToJson(const ncfr::Grid& grid)
{
    return {
        {QStringLiteral("x"), grid.width()},
        {QStringLiteral("y"), grid.height()},
        {QStringLiteral("z"), grid.depth()},
    };
}

QJsonArray selectedFuelsToJson(const ncfr::BuildRequest& request)
{
    QJsonArray array;
    for (int fuelIndex : request.fuelIndices)
    {
        array.append(fuelToJson(fuelIndex));
    }
    return array;
}

QJsonArray selectedModeratorsToJson(const ncfr::BuildRequest& request)
{
    QJsonArray array;
    for (int moderatorIndex : request.selectedModeratorTypeIndices)
    {
        const ncfr::ModeratorType& moderator = ncfr::moderatorTypes().at(static_cast<size_t>(moderatorIndex));
        array.append(QJsonObject{
            {QStringLiteral("index"), moderatorIndex},
            {QStringLiteral("nameZh"), fromUtf8String(moderator.nameZh)},
            {QStringLiteral("nameEn"), fromUtf8String(moderator.nameEn)},
            {QStringLiteral("fluxFactor"), moderator.fluxFactor},
        });
    }
    return array;
}

QJsonArray selectedReflectorsToJson(const ncfr::BuildRequest& request)
{
    QJsonArray array;
    for (int reflectorIndex : request.selectedReflectorTypeIndices)
    {
        const ncfr::ReflectorType& reflector = ncfr::reflectorTypes().at(static_cast<size_t>(reflectorIndex));
        array.append(QJsonObject{
            {QStringLiteral("index"), reflectorIndex},
            {QStringLiteral("registryName"), fromUtf8String(reflector.registryName)},
            {QStringLiteral("nameZh"), fromUtf8String(reflector.nameZh)},
            {QStringLiteral("nameEn"), fromUtf8String(reflector.nameEn)},
            {QStringLiteral("reflectivity"), reflector.reflectivity},
        });
    }
    return array;
}

QJsonObject irradiatorRecipeToJson(int recipeIndex)
{
    if (recipeIndex < 0 || recipeIndex >= static_cast<int>(ncfr::irradiatorRecipeTypes().size()))
    {
        return {};
    }
    const ncfr::IrradiatorRecipeType& recipe = ncfr::irradiatorRecipeTypes().at(static_cast<size_t>(recipeIndex));
    return {
        {QStringLiteral("index"), recipeIndex},
        {QStringLiteral("inputName"), fromUtf8String(recipe.inputName)},
        {QStringLiteral("outputName"), fromUtf8String(recipe.outputName)},
        {QStringLiteral("nameZh"), fromUtf8String(recipe.nameZh)},
        {QStringLiteral("nameEn"), fromUtf8String(recipe.nameEn)},
        {QStringLiteral("heatPerFlux"), recipe.heatPerFlux},
    };
}

QJsonObject requestToJson(const ncfr::BuildRequest& request)
{
    QString generationMode = QStringLiteral("normal");
    if (request.massProduction.has_value())
    {
        generationMode = QStringLiteral("massProduction");
    }
    else if (request.fuelIndices.size() == 5)
    {
        generationMode = QStringLiteral("irradiator");
    }

    QJsonObject object{
        {QStringLiteral("generationMode"), generationMode},
        {QStringLiteral("fuelCells"), selectedFuelsToJson(request)},
        {QStringLiteral("sourceCount"), ncfr::requiredSourceCount(request)},
        {QStringLiteral("selectedModerators"), selectedModeratorsToJson(request)},
        {QStringLiteral("selectedReflectors"), selectedReflectorsToJson(request)},
    };
    if (request.massProduction.has_value())
    {
        const ncfr::MassProductionSpec& mass = *request.massProduction;
        const int endpointFuelIndex = request.fuelIndices.at(0);
        const int middleFuelIndex = request.fuelIndices.at(1);
        object.insert(QStringLiteral("massProduction"), QJsonObject{
            {QStringLiteral("lengthCells"), mass.lengthCells},
            {QStringLiteral("widthCells"), mass.widthCells},
            {QStringLiteral("heightCells"), mass.heightCells},
            {QStringLiteral("cellCount"), mass.cellCount()},
            {QStringLiteral("ignitionMode"), QStringLiteral("externalNeutronSource")},
            {QStringLiteral("fuelRoles"), QJsonObject{
                 {QStringLiteral("endpoint"), fuelToJson(endpointFuelIndex)},
                 {QStringLiteral("middle"), fuelToJson(middleFuelIndex)},
             }},
        });
    }
    else if (request.fuelIndices.size() == 5)
    {
        const QJsonObject recipe = irradiatorRecipeToJson(request.irradiatorRecipeIndex);
        if (!recipe.isEmpty())
        {
            object.insert(QStringLiteral("selectedIrradiatorRecipe"), recipe);
        }
    }
    return object;
}

QJsonObject massProductionActivationToJson(const ncfr::BuildRequest& request, const ncfr::Grid& grid)
{
    if (!request.massProduction.has_value())
    {
        return {};
    }

    std::set<int> fuelLayers;
    for (const ncfr::Pos& pos : grid.interiorPositions())
    {
        if (grid.at(pos.x, pos.y, pos.z).kind == ncfr::BlockKind::FuelCell)
        {
            fuelLayers.insert(pos.y);
        }
    }

    QJsonArray sources;
    for (int z = 0; z < grid.depth(); ++z)
    {
        for (int y = 0; y < grid.height(); ++y)
        {
            for (int x = 0; x < grid.width(); ++x)
            {
                if (grid.at(x, y, z).kind != ncfr::BlockKind::Source)
                {
                    continue;
                }
                const ncfr::Pos source{x, y, z};
                const int targetIndex = ncfr::sourcePrimingTargetIndex(grid, source);
                QJsonObject target;
                if (targetIndex >= 0)
                {
                    const int targetX = targetIndex % grid.width();
                    const int targetYZ = targetIndex / grid.width();
                    target = QJsonObject{
                        {QStringLiteral("index"), targetIndex},
                        {QStringLiteral("x"), targetX},
                        {QStringLiteral("y"), targetYZ % grid.height()},
                        {QStringLiteral("z"), targetYZ / grid.height()},
                    };
                }
                sources.append(QJsonObject{
                    {QStringLiteral("x"), x},
                    {QStringLiteral("y"), y},
                    {QStringLiteral("z"), z},
                    {QStringLiteral("target"), target},
                });
            }
        }
    }

    QJsonArray ignitionChannels;
    for (const ncfr::Pos& pos : grid.interiorPositions())
    {
        if (fuelLayers.find(pos.y) == fuelLayers.end())
        {
            continue;
        }
        const ncfr::Block& block = grid.at(pos.x, pos.y, pos.z);
        if (block.kind != ncfr::BlockKind::Moderator && block.kind != ncfr::BlockKind::Reflector)
        {
            continue;
        }
        ignitionChannels.append(QJsonObject{
            {QStringLiteral("x"), pos.x},
            {QStringLiteral("y"), pos.y},
            {QStringLiteral("z"), pos.z},
            {QStringLiteral("kind"), blockKindKey(block.kind)},
            {QStringLiteral("type"), block.type},
        });
    }

    std::map<int, int> fuelCounts;
    for (const ncfr::Pos& pos : grid.interiorPositions())
    {
        const ncfr::Block& block = grid.at(pos.x, pos.y, pos.z);
        if (block.kind == ncfr::BlockKind::FuelCell)
        {
            ++fuelCounts[block.type];
        }
    }
    QJsonArray fuelTypeCounts;
    for (const auto& entry : fuelCounts)
    {
        fuelTypeCounts.append(QJsonObject{
            {QStringLiteral("fuel"), fuelToJson(entry.first)},
            {QStringLiteral("count"), entry.second},
        });
    }
    return QJsonObject{
        {QStringLiteral("ignitionMode"), QStringLiteral("externalNeutronSource")},
        {QStringLiteral("fuelTypeCounts"), fuelTypeCounts},
        {QStringLiteral("sources"), sources},
        {QStringLiteral("ignitionChannels"), ignitionChannels},
    };
}

QJsonDocument resultToJsonDocument(const ncfr::OptimizationResult& result)
{
    QJsonObject metrics{
        {QStringLiteral("coolingMargin"), static_cast<qint64>(result.coolingMargin)},
        {QStringLiteral("usefulBlocks"), result.usefulBlocks},
        {QStringLiteral("disconnectedFunctionalBlocks"), result.disconnectedFunctionalBlocks},
        {QStringLiteral("functionalIrradiators"), result.functionalIrradiators},
        {QStringLiteral("irradiatorFlux"), result.irradiatorFlux},
        {QStringLiteral("requiredSourceCount"), result.requiredSourceCount},
        {QStringLiteral("effectiveSourceCount"), result.effectiveSourceCount},
        {QStringLiteral("partialResult"), result.partialResult},
    };

    QJsonObject document{
        {QStringLiteral("schema"), QStringLiteral("nuclearcraft-fission-reactor-result")},
        {QStringLiteral("request"), requestToJson(result.request)},
        {QStringLiteral("internalSize"), sizeToJson(result.grid)},
        {QStringLiteral("externalSize"), fullSizeToJson(result.grid)},
        {QStringLiteral("metrics"), metrics},
        {QStringLiteral("grid"), gridToJson(result.grid)},
    };
    const QJsonObject activation = massProductionActivationToJson(result.request, result.grid);
    if (!activation.isEmpty())
    {
        document.insert(QStringLiteral("activation"), activation);
    }
    return QJsonDocument(document);
}

QString resultExportDirectory()
{
    return QCoreApplication::applicationDirPath();
}

QString nextResultFilePath(const QString& directoryPath)
{
    QDir dir(directoryPath);
    for (int i = 0; ; ++i)
    {
        const QString path = dir.filePath(QString::fromUtf8("Result %1.json").arg(i));
        if (!QFileInfo::exists(path))
        {
            return path;
        }
    }
}

} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent)
{
    setWindowTitle(QString::fromUtf8("裂变反应堆搭建优化器"));
    resize(1180, 760);

    pageStack_ = new QStackedWidget(this);
    homePage_ = new HomePageWidget(pageStack_);
    pageStack_->addWidget(homePage_);
    setCentralWidget(pageStack_);

    connect(homePage_, &HomePageWidget::generationRequested, this, &MainWindow::openGenerationPage);
    connect(homePage_, &HomePageWidget::simulationRequested, this, &MainWindow::openSimulationPage);
    statusBar()->showMessage(QString::fromUtf8("请选择功能"));
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    if (generationThread_ != nullptr)
    {
        event->ignore();
        requestCancelGeneration();
        if (generationDialog_ != nullptr)
        {
            generationDialog_->raise();
            generationDialog_->activateWindow();
        }
        return;
    }
    QMainWindow::closeEvent(event);
}

void MainWindow::openGenerationPage()
{
    if (generationThread_ != nullptr || generationPage_ != nullptr || simulationPage_ != nullptr)
    {
        return;
    }

    generationPage_ = new GenerationPageWidget(homePage_->maximumReactorSize(), pageStack_);
    pageStack_->addWidget(generationPage_);
    connect(generationPage_, &GenerationPageWidget::backRequested, this, &MainWindow::showHomePage);
    connect(generationPage_, &GenerationPageWidget::generationRequested, this, [this](ncfr::BuildRequest request) {
        startGeneration(std::move(request));
    });
    connect(generationPage_, &GenerationPageWidget::exportRequested, this, &MainWindow::exportResultAsJson);
    connect(generationPage_, &GenerationPageWidget::statusMessageRequested, this, [this](const QString& message) {
        statusBar()->showMessage(message);
    });

    pageStack_->setCurrentWidget(generationPage_);
    statusBar()->showMessage(QString::fromUtf8("就绪"));
}

void MainWindow::openSimulationPage()
{
    if (generationThread_ != nullptr || generationPage_ != nullptr || simulationPage_ != nullptr)
    {
        return;
    }

    simulationPage_ = new SimulationPageWidget(homePage_->maximumReactorSize(), pageStack_);
    pageStack_->addWidget(simulationPage_);
    connect(simulationPage_, &SimulationPageWidget::backRequested, this, &MainWindow::showHomePage);

    pageStack_->setCurrentWidget(simulationPage_);
    statusBar()->showMessage(QString::fromUtf8("模拟器就绪"));
}

void MainWindow::showHomePage()
{
    if (generationThread_ != nullptr || (generationPage_ == nullptr && simulationPage_ == nullptr))
    {
        return;
    }

    if (generationPage_ != nullptr)
    {
        pageStack_->removeWidget(generationPage_);
        generationPage_->deleteLater();
        generationPage_ = nullptr;
    }
    if (simulationPage_ != nullptr)
    {
        pageStack_->removeWidget(simulationPage_);
        simulationPage_->deleteLater();
        simulationPage_ = nullptr;
    }

    pageStack_->setCurrentWidget(homePage_);
    statusBar()->showMessage(QString::fromUtf8("请选择功能"));
}

void MainWindow::startGeneration(ncfr::BuildRequest request)
{
    if (generationThread_ != nullptr || generationPage_ == nullptr)
    {
        return;
    }

    const bool massProduction = request.massProduction.has_value();
    if (!massProduction && request.fuelIndices.size() == 1)
    {
        const int fuelIndex = request.fuelIndices.front();
        if (fuelIndex >= 0 && fuelIndex < static_cast<int>(ncfr::fuels().size()) && ncfr::blocksNormalSingleFuelGeneration(ncfr::fuels().at(static_cast<size_t>(fuelIndex))))
        {
            QMessageBox::warning(
                this,
                QString::fromUtf8("燃料不适用于普通单燃料结构"),
                QString::fromUtf8("此种燃料基础发热超过 3715 H/t，采用单种燃料的输入方式难以生成满足要求的结构，建议采用低发热+高发热的输入组合以降低平均发热。"));
            return;
        }
    }
    if (!massProduction && request.fuelIndices.size() == 5)
    {
        try
        {
            const long long rawHeating = ncfr::irradiatorInputRawHeating(request);
            if (ncfr::blocksIrradiatorGeneration(rawHeating))
            {
                QMessageBox::warning(
                    this,
                    QString::fromUtf8("燃料不适用于辐照结构"),
                    QString::fromUtf8("辐照结构输入预检的总发热为 %1 H/t，超过 12905 H/t 上限，无法生成满足要求的结构。").arg(rawHeating));
                return;
            }
        }
        catch (const std::exception&)
        {
            // Let the optimizer report structural input errors through its established worker path.
        }
    }

    generationPage_->setGenerationBusy(true);
    statusBar()->showMessage(QString::fromUtf8("正在生成方案中"));
    QApplication::setOverrideCursor(Qt::WaitCursor);
    generationCancelFlag_ = std::make_shared<std::atomic_bool>(false);
    const std::shared_ptr<std::atomic_bool> cancelFlag = generationCancelFlag_;
    showGenerationDialog();

    QThread* thread = QThread::create([this, request = std::move(request), cancelFlag]() {
        try
        {
            ncfr::OptimizationResult result = ncfr::optimizeLayout(request, cancelFlag.get());
            if (cancelFlag->load() && !result.partialResult)
            {
                throw ncfr::OptimizationCanceled();
            }
            QMetaObject::invokeMethod(
                this,
                [this, result = std::move(result)]() mutable {
                    finishGenerationSuccess(std::move(result));
                },
                Qt::QueuedConnection);
        }
        catch (const ncfr::OptimizationCanceled&)
        {
            QMetaObject::invokeMethod(
                this,
                [this]() {
                    finishGenerationCanceled();
                },
                Qt::QueuedConnection);
        }
        catch (const std::exception& ex)
        {
            if (cancelFlag->load())
            {
                QMetaObject::invokeMethod(
                    this,
                    [this]() {
                        finishGenerationCanceled();
                    },
                    Qt::QueuedConnection);
                return;
            }
            const QString message = exceptionMessageOrFallback(ex, QString::fromUtf8("生成方案失败，但优化器未提供具体错误信息。"));
            QMetaObject::invokeMethod(
                this,
                [this, message]() {
                    finishGenerationFailure(message);
                },
                Qt::QueuedConnection);
        }
        catch (...)
        {
            QMetaObject::invokeMethod(
                this,
                [this]() {
                    finishGenerationFailure(QString::fromUtf8("生成方案时发生未知错误。"));
                },
                Qt::QueuedConnection);
        }
    });

    generationThread_ = thread;
    connect(thread, &QThread::finished, this, [this, thread]() {
        if (generationThread_ == thread)
        {
            generationThread_ = nullptr;
            generationCancelFlag_.reset();
        }
        thread->deleteLater();
    });
    thread->start();
}

void MainWindow::showGenerationDialog()
{
    if (generationDialog_ != nullptr)
    {
        generationDialog_->raise();
        generationDialog_->activateWindow();
        return;
    }

    generationDialog_ = new GenerationProgressDialog(this);
    connect(generationDialog_, &GenerationProgressDialog::cancelRequested, this, &MainWindow::requestCancelGeneration);
    generationDialog_->show();
    generationDialog_->raise();
    generationDialog_->activateWindow();
}

void MainWindow::closeGenerationDialog()
{
    if (generationDialog_ == nullptr)
    {
        return;
    }

    GenerationProgressDialog* dialog = generationDialog_;
    generationDialog_ = nullptr;
    dialog->accept();
    dialog->deleteLater();
}

void MainWindow::requestCancelGeneration()
{
    if (generationCancelFlag_ != nullptr)
    {
        generationCancelFlag_->store(true);
    }
    statusBar()->showMessage(QString::fromUtf8("正在取消生成方案"));
}

void MainWindow::finishGenerationSuccess(ncfr::OptimizationResult result)
{
    const bool partialResult = result.partialResult;
    closeGenerationDialog();
    QApplication::restoreOverrideCursor();
    if (generationPage_ != nullptr)
    {
        generationPage_->showResult(std::move(result));
        generationPage_->setGenerationBusy(false);
    }
    statusBar()->showMessage(partialResult ? QString::fromUtf8("已显示总散热量最高的布局（未完成最终方案）") : QString::fromUtf8("生成完成"));
}

void MainWindow::finishGenerationCanceled()
{
    closeGenerationDialog();
    QApplication::restoreOverrideCursor();
    if (generationPage_ != nullptr)
    {
        generationPage_->setGenerationBusy(false);
    }
    statusBar()->showMessage(QString::fromUtf8("已取消生成"));
}

void MainWindow::finishGenerationFailure(const QString& message)
{
    closeGenerationDialog();
    QApplication::restoreOverrideCursor();
    if (generationPage_ != nullptr)
    {
        generationPage_->clearResult();
        generationPage_->setGenerationBusy(false);
    }
    statusBar()->showMessage(QString::fromUtf8("生成失败：%1").arg(message));
    if (message.contains(QString::fromUtf8("无符合要求的方案")))
    {
        QMessageBox::warning(this, QString::fromUtf8("生成失败"), message);
    }
}

void MainWindow::exportResultAsJson()
{
    const ncfr::OptimizationResult* result = generationPage_ != nullptr ? generationPage_->currentResult() : nullptr;
    if (result == nullptr)
    {
        return;
    }

    const QString exportDirectory = resultExportDirectory();
    if (exportDirectory.isEmpty())
    {
        QMessageBox::critical(this, QString::fromUtf8("导出失败"), QString::fromUtf8("未找到程序所在目录。"));
        return;
    }

    const QString filePath = nextResultFilePath(exportDirectory);
    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly | QIODevice::Text))
    {
        QMessageBox::critical(this, QString::fromUtf8("导出失败"), QString::fromUtf8("无法创建文件：%1").arg(filePath));
        return;
    }

    const QByteArray json = resultToJsonDocument(*result).toJson(QJsonDocument::Indented);
    if (file.write(json) != json.size())
    {
        file.close();
        QFile::remove(filePath);
        QMessageBox::critical(this, QString::fromUtf8("导出失败"), QString::fromUtf8("写入文件失败：%1").arg(filePath));
        return;
    }

    file.close();
    statusBar()->showMessage(QString::fromUtf8("已导出：%1").arg(filePath));
    QMessageBox::information(this, QString::fromUtf8("导出完成"), QString::fromUtf8("已导出到：\n%1").arg(filePath));
}
