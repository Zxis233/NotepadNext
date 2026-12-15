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

#include "Finder.h"

#include "UndoAction.h"

Finder::Finder(ScintillaNext *editor) :
    editor(editor)
{
}

void Finder::setEditor(ScintillaNext *editor)
{
    if (editor != this->editor)
        emptyPosition = INVALID_POSITION;
    this->editor = editor;
}

int Finder::searchFlags() const
{
    return static_cast<int>(find_options.flags);
}

bool Finder::isRegexSearch() const
{
    return Scintilla::FlagSet(find_options.flags, Scintilla::FindOption::RegExp);
}

Sci_CharacterRange Finder::searchTarget(Sci_Position start, Sci_Position end)
{
    const QByteArray searchText = find_options.text.toUtf8();

    editor->setTargetRange(start, end);

    if (editor->searchInTarget(searchText.length(), searchText.constData()) == INVALID_POSITION) {
        return {INVALID_POSITION, INVALID_POSITION};
    }

    return {
        static_cast<Sci_PositionCR>(editor->targetStart()),
        static_cast<Sci_PositionCR>(editor->targetEnd())
    };
}

FindResult Finder::findNext()
{
    return findNextFrom(editor->selectionEnd());
}

bool Finder::repeatsEmptyMatch(Sci_Position position) const
{
    return position == emptyPosition && find_options.text == emptyOptions.text
        && find_options.flags == emptyOptions.flags;
}

FindResult Finder::rememberMatch(FindResult result)
{
    emptyPosition = INVALID_POSITION;
    if (result && result.range.cpMin == result.range.cpMax) {
        emptyPosition = result.range.cpMin;
        emptyOptions = find_options;
    }
    return result;
}

FindResult Finder::findNextFrom(Sci_Position startPos)
{
    FindResult result;

    if (find_options.text.isEmpty())
        return result;

    editor->setSearchFlags(searchFlags());

    const bool advance = repeatsEmptyMatch(startPos);
    if (!advance || startPos < editor->length())
        result.range = searchTarget(advance ? editor->positionAfter(startPos) : startPos, editor->length());

    // Return the valid result, or if not wrap around, go ahead and return it anyways
    if (result || !find_options.wrapAround)
        return rememberMatch(result);

    result.range = searchTarget(0, startPos);
    if (advance && result.range.cpMin == startPos && result.range.cpMax == startPos)
        return rememberMatch({});

    if (result)
        result.wrapped = true;

    return rememberMatch(result);
}

FindResult Finder::findPrev()
{
    FindResult result;

    if (find_options.text.isEmpty())
        return result;

    const Sci_Position startPos = editor->selectionStart();

    editor->setSearchFlags(searchFlags());

    // A target with start > end searches backwards.
    const bool advance = repeatsEmptyMatch(startPos);
    if (!advance || startPos > 0)
        result.range = searchTarget(advance ? editor->positionBefore(startPos) : startPos, 0);

    // Return the valid result, or if not wrap around, go ahead and return it anyways
    if (result || !find_options.wrapAround)
        return rememberMatch(result);

    result.range = searchTarget(editor->length(), startPos);
    if (advance && result.range.cpMin == startPos && result.range.cpMax == startPos)
        return rememberMatch({});

    if (result)
        result.wrapped = true;

    return rememberMatch(result);
}

int Finder::count()
{
    if (find_options.text.isEmpty())
        return 0;

    int total = 0;

    forEachMatch([&total](int start, int end) {
        Q_UNUSED(start);
        ++total;
        return end;
    });

    return total;
}

FindResult Finder::replaceSelectionIfMatch(const QString &replaceText)
{
    FindResult result;

    if (find_options.text.isEmpty() || editor->readOnly())
        return result;

    const Sci_Position selectionStart = editor->selectionStart();
    const Sci_Position selectionEnd = editor->selectionEnd();

    if (selectionStart == selectionEnd && !repeatsEmptyMatch(selectionStart))
        return result;
    editor->setSearchFlags(searchFlags());
    result.range = searchTarget(selectionStart, selectionEnd);

    if (!result || result.range.cpMin != selectionStart || result.range.cpMax != selectionEnd)
        return {};

    const QByteArray replacementText = replaceText.toUtf8();

    if (isRegexSearch()) {
        editor->replaceTargetRE(replacementText.length(), replacementText.constData());
    }
    else {
        editor->replaceTarget(replacementText.length(), replacementText.constData());
    }

    result.range = {
        static_cast<Sci_PositionCR>(editor->targetStart()),
        static_cast<Sci_PositionCR>(editor->targetEnd())
    };

    emptyPosition = selectionStart == selectionEnd ? result.range.cpMax : INVALID_POSITION;
    return result;
}

int Finder::replaceAll(const QString &replaceText)
{
    if (find_options.text.isEmpty() || editor->readOnly())
        return 0;

    emptyPosition = INVALID_POSITION;
    editor->setSearchFlags(searchFlags());

    UndoAction undoAction(editor);

    int total = 0;

    if (isRegexSearch()) {
        editor->forEachRegexMatch(find_options.text, [&](auto start, auto end, const auto &match) {
            const auto bytes = SearchText::expand(replaceText, &match).toUtf8();
            editor->setTargetRange(start, end);
            const auto written = editor->replaceTarget(bytes.size(), bytes.constData());
            if (written < 0)
                return start - 1;
            ++total;
            return start + written;
        }, {0, static_cast<Sci_PositionCR>(editor->length())});
        return total;
    }

    const auto search = find_options.text.toUtf8();
    const auto replacement = replaceText.toUtf8();
    Sci_Position position = 0;
    while (position < editor->length()) {
        editor->setTargetRange(position, editor->length());
        const auto start = editor->searchInTarget(search.size(), search.constData());
        if (start == INVALID_POSITION || editor->targetEnd() <= start)
            break;
        const auto written = editor->replaceTarget(replacement.size(), replacement.constData());
        if (written < 0)
            break;
        position = start + written;
        ++total;
    }

    return total;
}
