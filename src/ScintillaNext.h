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


#ifndef SCINTILLANEXT_H
#define SCINTILLANEXT_H

#include "RangeAllocator.h"
#include "ScintillaEdit.h"
#include "DocumentFormat.h"
#include "FileEncoding.h"
#include "SearchText.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>




class ScintillaNext : public ScintillaEdit
{
    Q_OBJECT

public:
    static bool isRangeValid(const Sci_CharacterRange &range)
    {
        return range.cpMin != INVALID_POSITION && range.cpMax != INVALID_POSITION;
    }

    explicit ScintillaNext(QString name, QWidget *parent = Q_NULLPTR);
    virtual ~ScintillaNext();

    static ScintillaNext *fromFile(const QString &filePath, bool tryToCreate=false,
                                 FileEncoding::Type encoding=FileEncoding::Auto, bool useEncodingHistory=true);
    static ScintillaNext *fromSessionFile(const QString &filePath);
    static QString eolModeToString(int eolMode);
    static int stringToEolMode(QString eolMode);

    int allocateIndicator(const QString &name);

    template<typename Func>
    void forEachMatch(const QString &text, Func callback) { forEachMatch(text.toUtf8(), callback); }

    template<typename Func>
    void forEachMatch(const QByteArray &byteArray, Func callback) { forEachMatchInRange(byteArray, callback, {0, (Sci_PositionCR)length()}); }

    template<typename Func>
    void forEachMatchInRange(const QByteArray &byteArray, Func callback, Sci_CharacterRange range);

    template<typename Func>
    void forEachRegexMatch(const QString &pattern, Func callback, Sci_CharacterRange range);

    template<typename Func>
    void forEachLineInSelection(int selection, Func callback);

    void goToRange(const Sci_CharacterRange &range);

    QByteArray eolString() const;
    const DocumentFormat &documentFormat();
    bool needsFormatUpdate() const { return formatDirty; }

    bool lineIsEmpty(int line);

    void deleteLine(int line);

    void cutAllowLine();

    Sci_CharacterRange getContextText();
    Sci_CharacterRange wordAtPosition(int pos);

    void modifyFoldLevels(int level, int action);
    void foldAllLevels(int level);
    void unFoldAllLevels(int level);
    void unfoldAllExceptSelected();
    void foldAllExceptSelected();

    void deleteLeadingEmptyLines();
    void deleteTrailingEmptyLines();

    bool isFile() const;
    QFileInfo getFileInfo() const;

    bool isSavedToDisk() const;
    bool canSaveToDisk() const;

    QString getName() const { return name; }
    void setName(const QString &name);
    QString getPath() const;
    QString getFilePath() const;

    // NOTE: this is dangerous and should only be used in very rare situations
    void setFileInfo(const QString &filePath);

    void detachFileInfo(const QString &newName);

    enum FileStateChange {
        NoChange,
        Modified,
        Deleted,
        Restored,
    };

    enum BufferType {
        New, // A temporary buffer, e.g. "New 1"
        File, // Buffer tied to a file on the file system
        FileMissing, // Buffer with a missing file on the file system
    };

    enum class BomType {
        None,
        Utf8,
        Utf16LE,
        Utf16BE
    };

    BomType bom() const;
    FileEncoding::Type encoding() const { return fileEncoding; }
    FileEncoding::Type savedEncoding() const { return diskEncoding; }
    bool hasUnknownEncoding() const { return diskEncoding == FileEncoding::Unknown; }
    bool hasDetachedPreview() const;
    bool encodingWasDetected() const { return detectedLegacyEncoding; }
    static constexpr qint64 largeFileThreshold = 20 * 1024 * 1024;
    bool largeFileMode() const { return largeFile; }
    bool attachLoadedDocument(sptr_t document, const QFileInfo &source, FileEncoding::Type encoding,
                              bool detected, const DocumentFormat &details);
    void setEncoding(FileEncoding::Type encoding);
    void restoreEncoding(FileEncoding::Type encoding, FileEncoding::Type savedEncoding, bool detected);
    bool reloadFromDisk();
    bool reloadWithEncoding(FileEncoding::Type encoding);
    QString fileErrorString() const { return lastFileError; }
    QFileDevice::FileError saveSessionCopy(const QString &path);

    bool isTemporary() const { return temporary; }
    void setTemporary(bool temp);

    void setFoldMarkers(const QString &type);

    QString languageName;
    QByteArray languageSingleLineComment;

    #include "ScintillaEnums.h"


public slots:
    void close();
    QFileDevice::FileError save();
    void reload();
    void omitModifications();
    QFileDevice::FileError saveAs(const QString &newFilePath);
    QFileDevice::FileError saveCopyAs(const QString &filePath);
    bool rename(const QString &newFilePath);
    ScintillaNext::FileStateChange checkFileForStateChange();
    bool moveToTrash();

    void toggleCommentSelection();
    void commentLineSelection();
    void uncommentLineSelection();

    void convertIndentation(bool toTabs);

    void removeDuplicateLines();
    void removeConsecutiveDuplicateLines();

signals:
    void aboutToSave();
    void saved();
    void closed();
    void renamed();

    void lexerChanged();
    void indentationConverted();
    void reloaded();
    void encodingChanged();
    void fileReadFailed(const QString &message);

protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    QString name;
    BufferType bufferType = BufferType::New;
    FileEncoding::Type fileEncoding = FileEncoding::Utf8;
    FileEncoding::Type diskEncoding = FileEncoding::Utf8;
    bool detectedLegacyEncoding = false;
    bool largeFile = false;
    DocumentFormat format;
    bool formatDirty = true;
    QString lastFileError;
    QFileInfo fileInfo;
    QDateTime modifiedTime;
    RangeAllocator indicatorResources;

    bool temporary = false; // Temporary file loaded from a session. It can either be a 'New' file or actual 'File'

    bool readFromDisk(QFile &file, FileEncoding::Type encoding=FileEncoding::Auto, bool sessionSnapshot=false);
    void replaceDocument(const QByteArray &contents, FileEncoding::Type encoding, bool readOnly, bool detected);
    void initializeDocument(FileEncoding::Type encoding, bool readOnly, bool detected);
    void confirmSavedEncoding();
    QDateTime fileTimestamp();
    void updateTimestamp();
    void setFoldsExceptSelected(bool expand);

};

template<typename Func>
void ScintillaNext::forEachLineInSelection(int selection, Func callback)
{
    int lineStart = lineFromPosition(selectionNStart(selection));
    int lineEnd = lineFromPosition(selectionNEnd(selection));

    for (int curLine = lineStart; curLine <= lineEnd; ++curLine) {
        callback(curLine);
    }
}

// Stick this in the header file...because C++, that's why
template<typename Func>
void ScintillaNext::forEachMatchInRange(const QByteArray &text, Func callback, Sci_CharacterRange range)
{
    if (text.isEmpty())
        return;
    if (searchFlags() & SCFIND_REGEXP) {
        forEachRegexMatch(QString::fromUtf8(text), [&](auto start, auto end, const auto &) {
            return callback(start, end);
        }, range);
        return;
    }

    // SearchInTarget accepts an explicit length, including embedded NUL bytes.
    const auto savedStart = targetStart();
    const auto savedEnd = targetEnd();
    while (range.cpMin < range.cpMax) {
        setTargetRange(range.cpMin, range.cpMax);
        if (searchInTarget(text.size(), text.constData()) == INVALID_POSITION)
            break;
        const auto next = callback(targetStart(), targetEnd());
        if (next <= range.cpMin)
            break;
        range.cpMin = next;
    }
    setTargetRange(savedStart, savedEnd);
}

template<typename Func>
void ScintillaNext::forEachRegexMatch(const QString &pattern, Func callback, Sci_CharacterRange range)
{
    const auto re = SearchText::expression(pattern, searchFlags() & SCFIND_MATCHCASE);
    if (pattern.isEmpty() || !re.isValid())
        return;

    // Match an immutable snapshot. Qt advances past empty matches, including at EOF.
    // The callback returns the byte position after the (possibly replaced) match.
    const auto size = length();
    const QString subject = size ? QString::fromUtf8(reinterpret_cast<const char *>(rangePointer(0, size)), size)
                                 : QStringLiteral("");
    qsizetype offset = countCodeUnits(0, range.cpMin);
    const auto limit = range.cpMax == size ? subject.size() : countCodeUnits(0, range.cpMax);
    Sci_Position position = range.cpMin;
    auto matches = re.globalMatch(subject, offset);
    while (matches.hasNext()) {
        const auto match = matches.next();
        if (match.capturedEnd() > limit)
            break;
        const auto start = positionRelativeCodeUnits(position, match.capturedStart() - offset);
        if (start < position)
            break;
        const auto end = positionRelativeCodeUnits(start, match.capturedLength());
        if (end < start)
            break;
        position = callback(start, end, match);
        if (position < start)
            break;
        offset = match.capturedEnd();
    }
}

#endif // SCINTILLANEXT_H
