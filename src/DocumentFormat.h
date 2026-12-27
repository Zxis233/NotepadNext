// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef DOCUMENTFORMAT_H
#define DOCUMENTFORMAT_H

#include <QByteArrayView>

struct DocumentFormat
{
    // Scintilla stores text in two contiguous ranges separated by an editing gap.
    static DocumentFormat detect(QByteArrayView first, QByteArrayView second = {});

    qsizetype crlf = 0;
    qsizetype lf = 0;
    qsizetype cr = 0;
    int eolMode = -1;
    bool mixedEols() const { return (crlf > 0) + (lf > 0) + (cr > 0) > 1; }

    qsizetype spaceLines = 0;
    qsizetype tabLines = 0;
    qsizetype irregularLines = 0;
    qsizetype maxTabPadding = 0;
    int spaceWidth = 0;
    bool prefersTabs() const { return tabLines > 0 && tabLines >= 2 * (spaceLines + irregularLines); }
    bool mixedIndentation(int tabWidth) const;
};

#endif
