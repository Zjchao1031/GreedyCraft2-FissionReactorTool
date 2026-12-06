#pragma once

#include <QDialog>

class QCloseEvent;
class QLabel;
class QPushButton;

class GenerationProgressDialog final : public QDialog
{
    Q_OBJECT

public:
    explicit GenerationProgressDialog(QWidget* parent = nullptr);

    void requestCancel();
    void reject() override;

signals:
    void cancelRequested();

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    QLabel* label_ = nullptr;
    QPushButton* cancelButton_ = nullptr;
    bool cancelRequested_ = false;
};
