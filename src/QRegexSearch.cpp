/*
 * This file is part of Notepad Next.
 * Copyright 2019 Justin Dailey
 *
 * Notepad Next is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Notepad Next is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Notepad Next.  If not, see <https://www.gnu.org/licenses/>.
 */


#include "QRegexSearch.h"
#include "SearchText.h"

#include <QtGlobal>
#include <QRegularExpression>

using namespace Scintilla;

#ifdef SCI_OWNREGEX
RegexSearchBase *Scintilla::Internal::CreateRegexSearch(CharClassify *charClassTable)
{
    Q_UNUSED(charClassTable);

    qInfo(Q_FUNC_INFO);

    return new QRegexSearch();
}
#endif

QRegexSearch::QRegexSearch()
{

}

Sci::Position QRegexSearch::FindText(Document *doc, Sci::Position minPos, Sci::Position maxPos, const char *s, bool caseSensitive, bool word, bool wordStart, Scintilla::FindOption flags, Sci::Position *length)
{
    Q_UNUSED(word)
    Q_UNUSED(wordStart)
    Q_UNUSED(flags)
    match = QRegularExpressionMatch();
    const bool backwards = minPos > maxPos;
    if (backwards)
        std::swap(minPos, maxPos);
    minPos = doc->MovePositionOutsideChar(minPos, 1, false);
    maxPos = doc->MovePositionOutsideChar(maxPos, -1, false);
    const auto re = SearchText::expression(QString::fromUtf8(s, *length), caseSensitive);
    if (!re.isValid())
        return -1;

    // Preserve context outside the target for anchors and lookarounds.
    const auto size = doc->Length();
    const QString subject = size ? QString::fromUtf8(doc->RangePointer(0, size), size) : QStringLiteral("");
    const auto first = doc->CountUTF16(0, minPos);
    const auto last = maxPos == size ? subject.size() : doc->CountUTF16(0, maxPos);
    auto matches = re.globalMatch(subject, first);
    while (matches.hasNext()) {
        const auto candidate = matches.next();
        if (candidate.capturedEnd() > last)
            break;
        match = candidate;
        if (!backwards)
            break;
    }
    if (!match.hasMatch())
        return -1;

    const auto start = doc->GetRelativePositionUTF16(minPos, match.capturedStart() - first);
    const auto end = doc->GetRelativePositionUTF16(start, match.capturedLength());
    *length = end - start;
    return start;
}

const char *QRegexSearch::SubstituteByPosition(Document *doc, const char *text, Sci::Position *length)
{
    Q_UNUSED(doc);
    if (!match.hasMatch())
        return nullptr;
    substituted = SearchText::expand(QString::fromUtf8(text, *length), &match).toUtf8();
    *length = substituted.size();
    return substituted.constData();
}
