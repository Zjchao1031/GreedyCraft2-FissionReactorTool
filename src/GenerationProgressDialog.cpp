#include "GenerationProgressDialog.h"

#include <QCloseEvent>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

GenerationProgressDialog::GenerationProgressDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle(QString::fromUtf8("请稍候"));
    setWindowModality(Qt::ApplicationModal);
    setWindowFlags(windowFlags() | Qt::CustomizeWindowHint | Qt::WindowTitleHint | Qt::WindowCloseButtonHint);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 22, 24, 22);
    layout->setSpacing(14);

    label_ = new QLabel(QString::fromUtf8("正在生成方案中"), this);
    label_->setAlignment(Qt::AlignCenter);
    layout->addWidget(label_);

    auto* progress = new QProgressBar(this);
    progress->setRange(0, 0);
    progress->setTextVisible(false);
    progress->setMinimumWidth(280);
    layout->addWidget(progress);

    cancelButton_ = new QPushButton(QString::fromUtf8("取消"), this);
    layout->addWidget(cancelButton_);
    connect(cancelButton_, &QPushButton::clicked, this, &GenerationProgressDialog::requestCancel);

    setFixedSize(sizeHint());
}

void GenerationProgressDialog::requestCancel()
{
    if (cancelRequested_)
    {
        return;
    }

    cancelRequested_ = true;
    if (label_ != nullptr)
    {
        label_->setText(QString::fromUtf8("正在取消计算，请稍候"));
    }
    if (cancelButton_ != nullptr)
    {
        cancelButton_->setEnabled(false);
    }
    emit cancelRequested();
}

void GenerationProgressDialog::reject()
{
    requestCancel();
}

void GenerationProgressDialog::closeEvent(QCloseEvent* event)
{
    requestCancel();
    event->ignore();
}
