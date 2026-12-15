#pragma once

#include <QRegularExpression>

namespace SearchText {

inline QRegularExpression expression(const QString &pattern, bool matchCase)
{
    auto options = QRegularExpression::MultilineOption | QRegularExpression::UseUnicodePropertiesOption;
    if (!matchCase)
        options |= QRegularExpression::CaseInsensitiveOption;
    return QRegularExpression(pattern, options);
}

// Parse once so escaped backslashes and captured text are never interpreted again.
inline QString expand(const QString &input, const QRegularExpressionMatch *match = nullptr)
{
    QString output;
    output.reserve(input.size());
    for (qsizetype i = 0; i < input.size(); ++i) {
        if (input.at(i) != u'\\' || i + 1 == input.size()) {
            output += input.at(i);
            continue;
        }

        const QChar ch = input.at(++i);
        switch (ch.unicode()) {
        case u'\\': output += u'\\'; break;
        case u'r': output += u'\r'; break;
        case u'n': output += u'\n'; break;
        case u't': output += u'\t'; break;
        case u'0': output += QChar(0x0000); break;
        default:
            if (match && ch >= u'1' && ch <= u'9') {
                int group = ch.digitValue();
                const int count = match->regularExpression().captureCount();
                if (i + 1 < input.size() && input.at(i + 1) >= u'0' && input.at(i + 1) <= u'9') {
                    const int twoDigits = group * 10 + input.at(i + 1).digitValue();
                    if (twoDigits <= count) {
                        group = twoDigits;
                        ++i;
                    }
                }
                if (group <= count) {
                    output += match->captured(group);
                    break;
                }
            }
            output += u'\\';
            output += ch;
        }
    }
    return output;
}

} // namespace SearchText
