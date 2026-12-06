#include "HomePageWidget.h"

#include "NumericSpinBox.h"
#include "Optimizer.h"

#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QVBoxLayout>

namespace {

struct FeatureCard
{
    QFrame* frame = nullptr;
    QPushButton* button = nullptr;
};

FeatureCard createFeatureCard(const QString& title, const QString& description, const QString& buttonText, QWidget* parent)
{
    auto* frame = new QFrame(parent);
    frame->setObjectName(QStringLiteral("featureCard"));
    frame->setStyleSheet(QStringLiteral(
        "QFrame#featureCard {"
        "  background: palette(base);"
        "  border: 1px solid palette(mid);"
        "  border-radius: 8px;"
        "}"));

    auto* layout = new QVBoxLayout(frame);
    layout->setContentsMargins(20, 18, 20, 18);
    layout->setSpacing(10);

    auto* titleLabel = new QLabel(title, frame);
    titleLabel->setStyleSheet(QStringLiteral("font-size: 18px; font-weight: 600;"));
    layout->addWidget(titleLabel);

    auto* descriptionLabel = new QLabel(description, frame);
    descriptionLabel->setWordWrap(true);
    descriptionLabel->setMinimumHeight(44);
    layout->addWidget(descriptionLabel);
    layout->addStretch(1);

    auto* button = new QPushButton(buttonText, frame);
    button->setMinimumHeight(38);
    layout->addWidget(button);

    return FeatureCard{frame, button};
}

QSpinBox* createMaximumSizeSpinBox(const QString& objectName, QWidget* parent)
{
    auto* spinBox = new NumericSpinBox(parent);
    spinBox->setObjectName(objectName);
    spinBox->setRange(ncfr::kMinReactorFrameSize, ncfr::kMaxReactorFrameSize);
    spinBox->setValue(ncfr::kDefaultReactorFrameSize);
    spinBox->setMinimumWidth(72);
    spinBox->setAlignment(Qt::AlignCenter);
    return spinBox;
}

QString startupNotice()
{
    return QString::fromUtf8(
        "请在使用本工具前仔细阅读以下注意事项：\n"
        "0.本工具包含两种功能：\n"
        "   普通结构生成:选择燃料单元的数量和燃料种类，输出可行的设计方案。\n"
        "   辐照结构生成:选择五种燃料，生成带辐照仓且运行速率最大的设计方案。\n"
        "1.中子源由非自启动燃料单元自动决定，生成方案统一显示为“任意中子源”。\n"
        "2.普通结构生成的普通模式支持 1、2、4 个燃料单元。\n"
        "3.量产模式支持选择两种非自启动燃料并填写长、宽、高燃料单元数量，长、宽、高范围均为 2～32。\n"
        "4.非自启动燃料按层自动放置有效中子源并校验点火传播；自启动燃料无需中子源。\n"
        "5.辐照结构生成固定为一个中心辐照仓和五个燃料单元。\n"
        "6.两个生成区域互相独立，每次点击一个区域内的生成方案按钮。\n"
        "7.普通模式和辐照模式可以检查燃料替换；量产模式不支持单格燃料替换。\n"
        "8.使用过程产生任何问题请在贪婪2交流1、4群@Atopts.\n");
}

} // namespace

HomePageWidget::HomePageWidget(QWidget* parent) : QWidget(parent)
{
    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(28, 24, 28, 24);
    rootLayout->setSpacing(16);

    auto* titleLabel = new QLabel(QString::fromUtf8("裂变反应堆优化器"), this);
    titleLabel->setAlignment(Qt::AlignCenter);
    titleLabel->setStyleSheet(QStringLiteral("font-size: 26px; font-weight: 700;"));
    rootLayout->addWidget(titleLabel);

    auto* subtitleLabel = new QLabel(QString::fromUtf8("请选择要使用的功能"), this);
    subtitleLabel->setAlignment(Qt::AlignCenter);
    subtitleLabel->setStyleSheet(QStringLiteral("font-size: 14px; color: palette(mid);"));
    rootLayout->addWidget(subtitleLabel);

    auto* cardsLayout = new QHBoxLayout();
    cardsLayout->setSpacing(16);
    const FeatureCard generationCard = createFeatureCard(
        QString::fromUtf8("裂变反应堆生成"),
        QString::fromUtf8("根据要求生成反应堆结构"),
        QString::fromUtf8("进入生成器"),
        this);
    const FeatureCard simulationCard = createFeatureCard(
        QString::fromUtf8("裂变反应堆模拟"),
        QString::fromUtf8("自己搭建反应堆结构，提供检查、纠错功能"),
        QString::fromUtf8("进入模拟器"),
        this);
    cardsLayout->addWidget(generationCard.frame, 1);
    cardsLayout->addWidget(simulationCard.frame, 1);
    rootLayout->addLayout(cardsLayout);

    auto* maximumSizeGroup = new QGroupBox(QString::fromUtf8("反应堆最大尺寸"), this);
    auto* maximumSizeLayout = new QHBoxLayout(maximumSizeGroup);
    maximumSizeLayout->setContentsMargins(10, 10, 10, 8);
    maximumSizeLayout->setSpacing(8);

    maximumSizeLayout->addWidget(new QLabel(QString::fromUtf8("长（x）"), maximumSizeGroup));
    maximumSizeXSpinBox_ = createMaximumSizeSpinBox(QStringLiteral("maximumSizeXSpinBox"), maximumSizeGroup);
    maximumSizeLayout->addWidget(maximumSizeXSpinBox_);
    maximumSizeLayout->addSpacing(16);
    maximumSizeLayout->addWidget(new QLabel(QString::fromUtf8("高（y）"), maximumSizeGroup));
    maximumSizeYSpinBox_ = createMaximumSizeSpinBox(QStringLiteral("maximumSizeYSpinBox"), maximumSizeGroup);
    maximumSizeLayout->addWidget(maximumSizeYSpinBox_);
    maximumSizeLayout->addSpacing(16);
    maximumSizeLayout->addWidget(new QLabel(QString::fromUtf8("宽（z）"), maximumSizeGroup));
    maximumSizeZSpinBox_ = createMaximumSizeSpinBox(QStringLiteral("maximumSizeZSpinBox"), maximumSizeGroup);
    maximumSizeLayout->addWidget(maximumSizeZSpinBox_);
    maximumSizeLayout->addStretch(1);
    rootLayout->addWidget(maximumSizeGroup);

    auto* noticeGroup = new QGroupBox(QString::fromUtf8("注意事项"), this);
    auto* noticeLayout = new QVBoxLayout(noticeGroup);
    noticeLayout->setContentsMargins(10, 12, 10, 10);

    auto* noticeScroll = new QScrollArea(noticeGroup);
    noticeScroll->setWidgetResizable(true);
    noticeScroll->setFrameShape(QFrame::NoFrame);

    auto* noticeLabel = new QLabel(startupNotice(), noticeScroll);
    noticeLabel->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    noticeLabel->setWordWrap(true);
    noticeLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    noticeLabel->setContentsMargins(8, 6, 8, 6);
    noticeScroll->setWidget(noticeLabel);
    noticeLayout->addWidget(noticeScroll);
    rootLayout->addWidget(noticeGroup, 1);

    connect(generationCard.button, &QPushButton::clicked, this, &HomePageWidget::generationRequested);
    connect(simulationCard.button, &QPushButton::clicked, this, &HomePageWidget::simulationRequested);
}

ncfr::ReactorSizeLimits HomePageWidget::maximumReactorSize() const noexcept
{
    return {
        maximumSizeXSpinBox_->value(),
        maximumSizeZSpinBox_->value(),
        maximumSizeYSpinBox_->value(),
    };
}
