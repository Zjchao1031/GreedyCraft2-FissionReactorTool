#pragma once

#include <QSpinBox>
#include <QValidator>

class NumericSpinBox final : public QSpinBox
{
public:
    using QSpinBox::QSpinBox;

protected:
    QValidator::State validate(QString& input, int& pos) const override
    {
        if (input.isEmpty())
        {
            return QValidator::Intermediate;
        }
        for (const QChar character : input)
        {
            if (character < QLatin1Char('0') || character > QLatin1Char('9'))
            {
                return QValidator::Invalid;
            }
        }
        return QSpinBox::validate(input, pos);
    }
};
