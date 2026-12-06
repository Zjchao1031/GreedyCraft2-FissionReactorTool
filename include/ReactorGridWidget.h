#pragma once

#include "Grid.h"

#include <QColor>
#include <QTableWidget>

class QMouseEvent;
class QWheelEvent;

class ReactorGridWidget : public QTableWidget {
    Q_OBJECT

public:
    explicit ReactorGridWidget(QWidget* parent = nullptr);

    void setGrid(const ncfr::Grid* grid);
    void setLayer(int layer);
    void refreshGrid();

    static QColor colorForKind(ncfr::BlockKind kind);

signals:
    void fuelCellClicked(int x, int y, int z, int index);
    void cellDragSegment(int fromX, int fromZ, int toX, int toZ, int y);
    void cellResetSegment(int fromX, int fromZ, int toX, int toZ, int y);

private:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

    void refresh();

    static QColor colorForBlock(const ncfr::Block& block);
    static QString shortNameForBlock(const ncfr::Block& block);

    const ncfr::Grid* grid_ = nullptr;
    int layer_ = 0;
    bool dragging_ = false;
    Qt::MouseButton dragButton_ = Qt::NoButton;
    int dragLastX_ = -1;
    int dragLastZ_ = -1;
};
