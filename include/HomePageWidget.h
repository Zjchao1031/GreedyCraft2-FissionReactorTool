#pragma once

#include "Optimizer.h"

#include <QWidget>

class QSpinBox;

class HomePageWidget final : public QWidget
{
    Q_OBJECT

public:
    explicit HomePageWidget(QWidget* parent = nullptr);
    ncfr::ReactorSizeLimits maximumReactorSize() const noexcept;

signals:
    void generationRequested();
    void simulationRequested();

private:
    QSpinBox* maximumSizeXSpinBox_ = nullptr;
    QSpinBox* maximumSizeZSpinBox_ = nullptr;
    QSpinBox* maximumSizeYSpinBox_ = nullptr;
};
